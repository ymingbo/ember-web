/*
 * ------------------------------------------------------------------------
 * 名称：local-rom-service.cpp
 * 说明：ROM 改写服务的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/local-rom-service.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "contracts/hardware/hardware-error.hpp"
#include "contracts/inspector/inspector-error.hpp"
#include "contracts/output/screenshot-service.hpp"
#include "contracts/runtime/runtime-error.hpp"
#include "logic/inspector/rom-disassembler.hpp"
#include "logic/inspector/rom-patch.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::inspector {

namespace api = contracts::inspector;
namespace hw = contracts::hardware;
namespace rt = contracts::runtime;

namespace {

/** 卡带存储区空间的前缀。 */
constexpr std::string_view CART_PREFIX = "cart.";
/** iNES 文件头的字节数。 */
constexpr std::size_t HEADER_SIZE = 16;
constexpr std::size_t PRG_UNIT = 16384;
constexpr std::size_t CHR_UNIT = 8192;
/** 补丁文件与写入文件的大小上限。 */
constexpr std::size_t MAX_FILE_BYTES = 16U * 1024U * 1024U;

[[noreturn]] void fail(std::string_view code, const std::string& message) { throw shared::CoreError(code, message); }

/** 运行与输出的错误码转成 inspector 的；其余原样返回。 */
std::string translate(const std::string& code) {
  if (code == rt::ERROR_NO_CARTRIDGE) return std::string(api::ERROR_NO_CARTRIDGE);
  if (code == rt::ERROR_NOT_POWERED) return std::string(api::ERROR_NOT_POWERED);
  if (code == rt::ERROR_DEBUG_UNSUPPORTED) return std::string(api::ERROR_UNSUPPORTED);
  if (code == contracts::output::ERROR_INVALID_FILE_NAME) return std::string(api::ERROR_INVALID_FILE_NAME);
  if (code == contracts::output::ERROR_FILE_FAILED) return std::string(api::ERROR_FILE_FAILED);
  if (code == contracts::output::ERROR_FILE_NOT_FOUND) return std::string(api::ERROR_FILE_NOT_FOUND);
  return code;
}

/** 一块 ROM 存储区。 */
struct Part {
  std::string id;
  /** prg、chr 或空。 */
  std::string section;
  std::size_t size{0};
};

/** 卡带上全部 ROM 存储区。 */
std::vector<Part> romParts(rt::DebugContext& context) {
  if (context.cartridge == nullptr) fail(api::ERROR_NO_CARTRIDGE, "没有插卡带");
  std::vector<Part> parts;
  for (const auto& item : context.cartridge->storageList()) {
    if (item.kind == hw::StorageKind::Rom) parts.push_back({item.id, item.fileSection, item.size});
  }
  return parts;
}

std::vector<std::uint8_t> readPart(rt::DebugContext& context, const Part& part) {
  std::vector<std::uint8_t> bytes(part.size);
  const hw::StorageRegion* region = context.cartridge->storage(part.id);
  if (region != nullptr && !bytes.empty()) region->readBlock(0, bytes);
  return bytes;
}

/** 换了卡带（主机序号变了）或还没记过时，记下全部 ROM 刚载入时的内容。 */
template <typename Baseline>
void ensureBaseline(rt::DebugContext& context, const std::vector<Part>& parts, Baseline& baseline) {
  if (baseline.valid && baseline.serial == context.machineSerial) return;
  baseline.bytes.clear();
  for (const Part& part : parts) baseline.bytes[part.id] = readPart(context, part);
  baseline.serial = context.machineSerial;
  baseline.valid = true;
}

std::uint64_t countChanged(const std::vector<std::uint8_t>& before, const std::vector<std::uint8_t>& now) {
  std::uint64_t changed = 0;
  for (std::size_t index = 0; index < before.size() && index < now.size(); ++index) {
    if (before[index] != now[index]) ++changed;
  }
  return changed;
}

template <typename Baseline>
api::RomReport buildReport(rt::DebugContext& context, const std::vector<Part>& parts, const Baseline& baseline) {
  api::RomReport report;
  for (const Part& part : parts) {
    const std::uint64_t changed = countChanged(baseline.bytes.at(part.id), readPart(context, part));
    report.storages.push_back({std::string(CART_PREFIX) + part.id, part.section, part.size, changed});
    report.changed += changed;
  }
  return report;
}

/** 按空间标识找 ROM 存储区；不是 ROM 存储区时抛出 inspector.unknownSpace。 */
const Part& findPart(const std::vector<Part>& parts, const std::string& space) {
  if (space.starts_with(CART_PREFIX)) {
    const std::string id = space.substr(CART_PREFIX.size());
    for (const Part& part : parts) {
      if (part.id == id) return part;
    }
  }
  fail(hw::ERROR_UNKNOWN_SPACE, "没有这个 ROM 空间：" + space + "（RAM 与总线空间请用 emu_memory 写）");
}

/** 由卡带信息生成 iNES 文件头；PRG 不是 16 KiB 的整数倍、CHR 不是 8 KiB 的整数倍时无法表示。 */
std::vector<std::uint8_t> makeHeader(const rt::CartridgeSummary& summary, std::size_t prgSize, std::size_t chrSize) {
  if (prgSize % PRG_UNIT != 0 || chrSize % CHR_UNIT != 0 || prgSize / PRG_UNIT > 255 || chrSize / CHR_UNIT > 255) {
    fail(api::ERROR_UNSUPPORTED, "PRG 或 CHR 的大小不是 iNES 文件头能表示的整数倍");
  }
  const auto mapper = static_cast<std::uint32_t>(summary.mapper);
  if (mapper > 255) fail(api::ERROR_UNSUPPORTED, "mapper 号超过 255，需要 NES 2.0 文件头，暂时不能存成 .nes");
  std::vector<std::uint8_t> header(HEADER_SIZE, 0);
  header[0] = 'N';
  header[1] = 'E';
  header[2] = 'S';
  header[3] = 0x1A;
  header[4] = static_cast<std::uint8_t>(prgSize / PRG_UNIT);
  header[5] = static_cast<std::uint8_t>(chrSize / CHR_UNIT);
  std::uint8_t flags6 = static_cast<std::uint8_t>((mapper & 0x0F) << 4);
  if (summary.mirroring == "vertical") flags6 |= 0x01;
  if (summary.mirroring == "four") flags6 |= 0x08;
  if (summary.battery) flags6 |= 0x02;
  header[6] = flags6;
  header[7] = static_cast<std::uint8_t>(mapper & 0xF0);
  return header;
}

/** 文件里的一段：PRG 或 CHR；没有时为空。 */
std::vector<std::uint8_t> sectionBytes(rt::DebugContext& context, const std::vector<Part>& parts, const std::string& section, const std::map<std::string, std::vector<std::uint8_t>>* original) {
  for (const Part& part : parts) {
    if (part.section != section) continue;
    if (original != nullptr) return original->at(part.id);
    return readPart(context, part);
  }
  return {};
}

/** 组成 .nes 文件：文件头加 PRG 加 CHR；original 不为空时用刚载入时的内容。 */
std::vector<std::uint8_t> buildNes(rt::DebugContext& context, const std::vector<Part>& parts, const rt::CartridgeSummary& summary, const std::map<std::string, std::vector<std::uint8_t>>* original) {
  std::vector<std::uint8_t> prg = sectionBytes(context, parts, "prg", original);
  const std::vector<std::uint8_t> chr = sectionBytes(context, parts, "chr", original);
  if (prg.empty()) fail(api::ERROR_NO_ROM_FILE, "这个卡带没有来自 NES 文件的 PRG，不能存成 NES 文件");
  std::vector<std::uint8_t> image = makeHeader(summary, prg.size(), chr.size());
  image.insert(image.end(), prg.begin(), prg.end());
  image.insert(image.end(), chr.begin(), chr.end());
  return image;
}

rt::CartridgeSummary requireSummary(rt::RuntimeService& runtime) {
  auto summary = runtime.cartridge();
  if (!summary.has_value()) fail(api::ERROR_NO_CARTRIDGE, "没有插卡带");
  return *std::move(summary);
}

}  // namespace

LocalRomService::LocalRomService(std::shared_ptr<rt::RuntimeService> runtime, std::shared_ptr<contracts::output::DebugFileWriter> files) : runtime_(std::move(runtime)), files_(std::move(files)) {}

void LocalRomService::translateErrors(const std::function<void()>& action) {
  try {
    action();
  } catch (const shared::CoreError& error) {
    const std::string code(error.code());
    const std::string translated = translate(code);
    if (translated == code) throw;
    throw shared::CoreError(translated, error.what());
  }
}

void LocalRomService::inspect(const std::function<void(rt::DebugContext&)>& action) {
  translateErrors([&] { runtime_->inspect(action); });
}

api::RomReport LocalRomService::status() {
  api::RomReport report;
  inspect([&](rt::DebugContext& context) {
    const std::vector<Part> parts = romParts(context);
    ensureBaseline(context, parts, baseline_);
    report = buildReport(context, parts, baseline_);
  });
  return report;
}

api::RomReport LocalRomService::write(const std::string& space, std::uint32_t address, std::span<const std::uint8_t> bytes) {
  api::RomReport report;
  inspect([&](rt::DebugContext& context) {
    const std::vector<Part> parts = romParts(context);
    ensureBaseline(context, parts, baseline_);
    const Part& part = findPart(parts, space);
    if (address > part.size || bytes.size() > part.size - address) {
      fail(hw::ERROR_SPACE_OUT_OF_RANGE, "空间 " + space + " 的大小是 " + std::to_string(part.size) + " 字节，访问 " + std::to_string(address) + " 起的 " + std::to_string(bytes.size()) + " 字节超出范围");
    }
    for (std::size_t index = 0; index < bytes.size(); ++index) context.cartridge->patchStorage(part.id, address + index, bytes[index]);
    report = buildReport(context, parts, baseline_);
    report.written = bytes.size();
  });
  return report;
}

api::RomReport LocalRomService::writeFile(const std::string& space, std::uint32_t address, const std::string& fileName) {
  std::vector<std::uint8_t> bytes;
  translateErrors([&] {
    files_->validateName(fileName);
    bytes = files_->readBytes(fileName, MAX_FILE_BYTES);
  });
  if (bytes.empty()) fail(api::ERROR_FILE_FAILED, "文件是空的，没有可写入的内容");
  return write(space, address, bytes);
}

api::RomReport LocalRomService::revert(const std::optional<std::string>& space) {
  api::RomReport report;
  inspect([&](rt::DebugContext& context) {
    const std::vector<Part> parts = romParts(context);
    ensureBaseline(context, parts, baseline_);
    std::optional<std::string> only;
    if (space.has_value()) only = findPart(parts, *space).id;
    for (const Part& part : parts) {
      if (only.has_value() && *only != part.id) continue;
      const std::vector<std::uint8_t>& original = baseline_.bytes.at(part.id);
      const std::vector<std::uint8_t> now = readPart(context, part);
      for (std::size_t index = 0; index < original.size(); ++index) {
        if (original[index] != now[index]) context.cartridge->patchStorage(part.id, index, original[index]);
      }
    }
    report = buildReport(context, parts, baseline_);
  });
  return report;
}

api::RomReport LocalRomService::saveNes(const std::string& fileName) {
  const rt::CartridgeSummary summary = requireSummary(*runtime_);
  translateErrors([&] { files_->validateName(fileName); });
  api::RomReport report;
  std::vector<std::uint8_t> image;
  inspect([&](rt::DebugContext& context) {
    const std::vector<Part> parts = romParts(context);
    ensureBaseline(context, parts, baseline_);
    image = buildNes(context, parts, summary, nullptr);
    report = buildReport(context, parts, baseline_);
  });
  translateErrors([&] { report.file = files_->writeBytes(fileName, image); });
  report.fileSize = image.size();
  return report;
}

api::RomReport LocalRomService::createPatch(const std::string& fileName, const std::string& format) {
  const rt::CartridgeSummary summary = requireSummary(*runtime_);
  translateErrors([&] { files_->validateName(fileName); });
  api::RomReport report;
  std::vector<std::uint8_t> patch;
  inspect([&](rt::DebugContext& context) {
    const std::vector<Part> parts = romParts(context);
    ensureBaseline(context, parts, baseline_);
    const std::vector<std::uint8_t> original = buildNes(context, parts, summary, &baseline_.bytes);
    const std::vector<std::uint8_t> modified = buildNes(context, parts, summary, nullptr);
    patch = format == "bps" ? createBps(original, modified) : createIps(original, modified);
    report = buildReport(context, parts, baseline_);
  });
  translateErrors([&] { report.file = files_->writeBytes(fileName, patch); });
  report.fileSize = patch.size();
  return report;
}

api::RomReport LocalRomService::applyPatch(const std::string& fileName) {
  const rt::CartridgeSummary summary = requireSummary(*runtime_);
  std::vector<std::uint8_t> patch;
  translateErrors([&] {
    files_->validateName(fileName);
    patch = files_->readBytes(fileName, MAX_FILE_BYTES);
  });
  api::RomReport report;
  inspect([&](rt::DebugContext& context) {
    const std::vector<Part> parts = romParts(context);
    ensureBaseline(context, parts, baseline_);
    const std::vector<std::uint8_t> current = buildNes(context, parts, summary, nullptr);
    const std::vector<std::uint8_t> target = logic::inspector::applyPatch(current, patch);
    // 文件头里的改动忽略，只把 PRG 与 CHR 里变了的字节写回 ROM
    std::size_t offset = HEADER_SIZE;
    std::uint64_t written = 0;
    for (const char* section : {"prg", "chr"}) {
      for (const Part& part : parts) {
        if (part.section != section) continue;
        for (std::size_t index = 0; index < part.size; ++index) {
          if (target[offset + index] != current[offset + index]) {
            context.cartridge->patchStorage(part.id, index, target[offset + index]);
            ++written;
          }
        }
        offset += part.size;
        break;
      }
    }
    report = buildReport(context, parts, baseline_);
    report.written = written;
  });
  return report;
}

api::RomDisassemblyReport LocalRomService::disassemble(const std::string& fileName, const std::string& cdlFile, std::uint32_t org, std::uint32_t bankSize, std::optional<std::uint32_t> lastBankOrg) {
  translateErrors([&] { files_->validateName(fileName); });
  if (org > 0xFFFF || (lastBankOrg.has_value() && *lastBankOrg > 0xFFFF)) fail(api::ERROR_INVALID_CDL, "org 要在 $0000 到 $FFFF 之间");
  std::vector<std::uint8_t> flags;
  if (!cdlFile.empty()) {
    translateErrors([&] {
      files_->validateName(cdlFile);
      flags = files_->readBytes(cdlFile, MAX_FILE_BYTES);
    });
  }
  const rt::CartridgeSummary summary = requireSummary(*runtime_);
  std::vector<std::uint8_t> prg;
  inspect([&](rt::DebugContext& context) {
    const std::vector<Part> parts = romParts(context);
    const auto found = std::find_if(parts.begin(), parts.end(), [](const Part& part) { return part.section == "prg"; });
    if (found == parts.end()) fail(api::ERROR_NO_ROM_FILE, "这个卡带没有来自 NES 文件的 PRG");
    prg = readPart(context, *found);
    if (cdlFile.empty()) {
      auto live = context.debugger.cdlFlags();
      if (!live.has_value()) fail(api::ERROR_NO_CDL, "还没有记录过代码与数据标记（先用 emu_record 的 cdl 开始标记、玩一会儿）");
      flags = std::move(*live);
    }
  });
  DisassembleOptions options;
  options.org = static_cast<std::uint16_t>(org);
  options.bankSize = bankSize != 0 ? bankSize : (prg.size() <= 0x8000 ? prg.size() : 0x4000);
  const bool sixteenK = options.bankSize == 0x4000 && prg.size() > options.bankSize;
  options.lastBankOrg = lastBankOrg.has_value() ? static_cast<std::uint16_t>(*lastBankOrg) : (sixteenK && org == 0x8000 ? std::uint16_t{0xC000} : options.org);
  options.title = summary.path.empty() ? "PRG 反汇编" : summary.path;
  const DisassembleResult result = disassemblePrg(prg, flags, options);
  api::RomDisassemblyReport report;
  report.banks = result.banks;
  report.codeBytes = result.codeBytes;
  report.dataBytes = result.dataBytes;
  report.labels = result.labels;
  report.lines = result.lines.size();
  translateErrors([&] { report.file = files_->writeLines(fileName, result.lines); });
  return report;
}

}  // namespace ember::logic::inspector
