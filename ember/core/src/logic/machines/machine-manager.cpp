/*
 * ------------------------------------------------------------------------
 * 名称：machine-manager.cpp
 * 说明：机型服务的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * ------------------------------------------------------------------------
 */

#include "logic/machines/machine-manager.hpp"

#include <algorithm>
#include <cctype>
#include <span>
#include <utility>

#include "contracts/machines/machines-error.hpp"
#include "logic/machines/known-roms.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/hash/crc32.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::logic::machines {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::machines;

namespace {

/** sb97 的 ROM：1024KB。 */
constexpr std::size_t SB97_PRG_SIZE = 1024 * 1024;
/** sb2000 的 ROM：512KB。 */
constexpr std::size_t SB2000_PRG_SIZE = 512 * 1024;
/** 步步高软驱一号与步步高 98 的 ROM：128KB、2048KB。 */
constexpr std::size_t BBG1_PRG_SIZE = 128 * 1024;
constexpr std::size_t BBG98_PRG_SIZE = 2048 * 1024;
/** 金字塔 PEC-9588 与 PEC-586(686) 的 ROM：512KB。 */
constexpr std::size_t PYRAMID_PRG_SIZE = 512 * 1024;
/** 裕兴的 ROM：1024KB（V8.0-C、V8.2-D、V8.3-D、V9.0-98 等学习卡都是这个大小）。 */
constexpr std::size_t YUXING_PRG_SIZE = 1024 * 1024;
/** 邦谷的 ROM：32KB（邦谷博士 PC Jr. 的 BIOS）或 128KB（KW2000、KW3000 的 BIOS，四组 32KB）。 */
constexpr std::size_t BUNG_PRG_SIZE = 32 * 1024;
constexpr std::size_t BUNG_KW_EXTRA_SIZE = 96 * 1024;
/** 中华学习机（CEC-I、CEC-E、CEC-2000）的 ROM：64KB（两块 32KB 的程序芯片依次拼成），后面可以再接 256KB 的汉字字库。 */
constexpr std::size_t CEC_PRG_SIZE = 64 * 1024;
constexpr std::size_t CEC_LIBRARY_SIZE = 256 * 1024;
/** 苹果 II 原版与 II+ 的系统 ROM：12KB（$D000-$FFFF）。 */
constexpr std::size_t APPLE2_PRG_SIZE = 12 * 1024;
/** 苹果 IIe 与苹果 IIe（增强版）的系统 ROM：16KB（$C000-$FFFF，前 4KB 是内部 ROM）。 */
constexpr std::size_t APPLE2E_PRG_SIZE = 16 * 1024;

/** 路径里最后一段（文件名）；两种分隔符都认。 */
std::string baseName(const std::string& path) {
  const auto position = path.find_last_of("/\\");
  return position == std::string::npos ? path : path.substr(position + 1);
}

/** 入库的 ROM 文件名必须以 .rom 结尾（不分大小写），与界面的文件选择、从目录添加的规则一致。 */
void requireRomName(const std::string& fileName) {
  std::string extension = fileName.size() >= 4 ? fileName.substr(fileName.size() - 4) : std::string();
  std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
  if (extension != ".rom") throw shared::CoreError(api::ERROR_ROM_INVALID, trf("ROM 文件的扩展名必须是 .rom：{fileName}", {{"fileName", fileName}}));
}

/**
 * 按内容认出一个机型的 ROM 版本：先按整个文件认；认不出且文件是“程序部分加可选部分”的大小（中华学习机在后面接了字库）时，
 * 再按前面的程序部分认一次，只认这个机型的版本。
 */
std::optional<KnownRom> recognize(const std::vector<std::uint8_t>& file, const std::string& machine, std::size_t prgSize, std::size_t optionalSize) {
  if (const auto whole = findKnownRom(shared::crc32(file)); whole && whole->machine == machine) return whole;
  if (optionalSize == 0 || file.size() != prgSize + optionalSize) return std::nullopt;
  const auto program = findKnownRom(shared::crc32(std::span<const std::uint8_t>(file.data(), prgSize)));
  if (program && program->machine == machine) return program;
  return std::nullopt;
}

/** 状态栏与文件列表里显示的 ROM 版本：认得出就是版本名，认不出用文件名。 */
std::string versionLabel(const std::vector<std::uint8_t>& file, const std::string& fileName, const std::string& machine, std::size_t prgSize, std::size_t optionalSize) {
  if (const auto known = recognize(file, machine, prgSize, optionalSize)) return std::string(known->version);
  return romLabel(shared::crc32(file), fileName);
}

}  // namespace

MachineManager::MachineManager(std::shared_ptr<api::RomStorage> storage, std::shared_ptr<contracts::runtime::RuntimeService> runtime, std::shared_ptr<platform::EventSink> events)
    : storage_(std::move(storage)),
      runtime_(std::move(runtime)),
      events_(std::move(events)),
      entries_{{"fc", tr("经典 FC"), false, true, 0},
               {"sb97", tr("小霸王 97"), true, true, SB97_PRG_SIZE},
               {"sb2000", tr("小霸王 2000"), true, true, SB2000_PRG_SIZE},
               {"bbg1", tr("步步高 软驱一号"), true, true, BBG1_PRG_SIZE},
               {"bbg98", tr("步步高 98"), true, true, BBG98_PRG_SIZE},
               {"pec9588", tr("金字塔 PEC-9588"), true, true, PYRAMID_PRG_SIZE, 0, 2},
               {"pec586", tr("金字塔 PEC-586(686)"), true, true, PYRAMID_PRG_SIZE},
               {"yuxingc", tr("裕兴 C 型"), true, true, YUXING_PRG_SIZE},
               {"yuxingd", tr("裕兴 D 型"), true, true, YUXING_PRG_SIZE},
               {"yuxing98", tr("裕兴 98 型"), true, true, YUXING_PRG_SIZE},
               {"yuxingf", tr("裕兴 F 型"), true, true, YUXING_PRG_SIZE},
               {"bung", tr("邦谷"), true, true, BUNG_PRG_SIZE, BUNG_KW_EXTRA_SIZE},
               {"cec1", tr("中华学习机 CEC-I"), true, true, CEC_PRG_SIZE, CEC_LIBRARY_SIZE, 2, true, true, true},
               {"cece", tr("中华学习机 CEC-E"), true, true, CEC_PRG_SIZE, CEC_LIBRARY_SIZE, 2, true, true, true},
               {"cec2000", tr("中华学习机 CEC-2000"), true, true, CEC_PRG_SIZE, CEC_LIBRARY_SIZE, 2, true, true, true},
               {"apple2", tr("苹果 II"), true, true, APPLE2_PRG_SIZE, 0, 2, true, true, true},
               {"apple2plus", tr("苹果 II+"), true, true, APPLE2_PRG_SIZE, 0, 2, true, true, true},
               {"apple2e", tr("苹果 IIe"), true, true, APPLE2E_PRG_SIZE, 0, 2, true, true, true},
               {"apple2ee", tr("苹果 IIe（增强版）"), true, true, APPLE2E_PRG_SIZE, 0, 2, true, true, true}} {}

const MachineManager::Entry& MachineManager::entry(const std::string& id) const {
  for (const Entry& candidate : entries_) {
    if (candidate.id == id) return candidate;
  }
  throw shared::CoreError(api::ERROR_NOT_FOUND, trf("没有这个机型：{id}", {{"id", id}}));
}

api::MachineInfo MachineManager::info(const Entry& item) const {
  api::MachineInfo result;
  result.id = item.id;
  result.name = item.name;
  result.needsRom = item.needsRom;
  result.supported = item.supported;
  result.expansionSlots = item.expansionSlots;
  result.z80CardAvailable = item.z80Card;
  if (item.z80Card) {
    const auto found = z80Installed_.find(item.id);
    result.z80Card = found != z80Installed_.end() && found->second;
  } else {
    result.z80Card = false;
  }
  result.ramCard128Available = item.ramCard128;
  if (item.ramCard128) {
    const auto found = ramCard128Installed_.find(item.id);
    result.ramCard128 = found != ramCard128Installed_.end() && found->second;
  } else {
    result.ramCard128 = false;
  }
  result.secondFloppy = item.secondFloppy;
  if (item.needsRom) {
    if (const auto stored = storage_->find(item.id)) result.rom = api::RomFile{stored->fileName, stored->size, labelOf(item, stored->fileName)};
  }
  return result;
}

std::string MachineManager::labelOf(const Entry& item, const std::string& fileName) const {
  try {
    const std::vector<std::uint8_t> rom = storage_->loadFile(item.id, fileName);
    checkRom(item, rom);
    return versionLabel(rom, fileName, item.id, item.prgSize, item.optionalSize);
  } catch (const shared::CoreError&) {
    // 保存的文件读不出或已经不合格时不让清单失败，只显示文件名。
    return fileName;
  }
}

void MachineManager::checkRom(const Entry& item, const std::vector<std::uint8_t>& file) {
  if (file.size() == item.prgSize || (item.optionalSize != 0 && file.size() == item.prgSize + item.optionalSize)) return;
  std::string accepted = std::to_string(item.prgSize / 1024) + "KB";
  if (item.optionalSize != 0) accepted += trf(" 或 {optionalSize}KB", {{"optionalSize", (item.prgSize + item.optionalSize) / 1024}});
  throw shared::CoreError(api::ERROR_ROM_INVALID, trf("{name} 的 ROM 必须是 {accepted} 的 ROM 文件，这个文件是 {file} 字节", {{"name", item.name}, {"accepted", accepted}, {"file", file.size()}}));
}

std::optional<KnownRom> MachineManager::identify(const std::vector<std::uint8_t>& file) const {
  if (const auto whole = findKnownRom(shared::crc32(file))) return whole;
  for (const Entry& candidate : entries_) {
    if (const auto program = recognize(file, candidate.id, candidate.prgSize, candidate.optionalSize)) return program;
  }
  return std::nullopt;
}

api::MachinesListResult MachineManager::list() const {
  api::MachinesListResult result;
  for (const Entry& candidate : entries_) result.machines.push_back(info(candidate));
  return result;
}

api::MachinesSetRomResult MachineManager::setRom(const api::MachinesSetRomParams& params) {
  const Entry& target = entry(params.machine);
  if (!target.needsRom) throw shared::CoreError(api::ERROR_ROM_NOT_NEEDED, trf("{name} 不需要 ROM", {{"name", target.name}}));
  if (!target.supported) throw shared::CoreError(api::ERROR_UNSUPPORTED, trf("{name} 暂未支持", {{"name", target.name}}));
  requireRomName(baseName(params.path));
  const std::vector<std::uint8_t> file = storage_->readSource(params.path);
  checkRom(target, file);
  storage_->store(target.id, baseName(params.path), file);
  storage_->select(target.id, baseName(params.path));
  events_->publish(api::MACHINES_CHANGED_EVENT, nlohmann::json(api::MachinesChangedData{target.id}));
  return api::MachinesSetRomResult{info(target)};
}

api::MachinesSetRomsResult MachineManager::setRoms(const api::MachinesSetRomsParams& params) {
  api::MachinesSetRomsResult result;
  std::vector<std::string> touched;
  for (const std::string& path : storage_->listSources(params.path)) {
    const std::string fileName = baseName(path);
    std::vector<std::uint8_t> file;
    try {
      file = storage_->readSource(path);
    } catch (const shared::CoreError&) {
      // 读不出或大得不像 ROM 的文件，当作认不出。
      result.skipped.push_back(api::RomSkipped{fileName, "unrecognized"});
      continue;
    }
    const auto known = identify(file);
    if (!known) {
      result.skipped.push_back(api::RomSkipped{fileName, "unrecognized"});
      continue;
    }
    const Entry& target = entry(std::string(known->machine));
    storage_->store(target.id, fileName, file);
    if (std::find(touched.begin(), touched.end(), target.id) == touched.end()) touched.push_back(target.id);
    // 机型还没有当前 ROM 时选用第一个（文件名最靠前的），之后的都只是可选版本。
    if (storage_->find(target.id)) {
      ++result.versions;
    } else {
      storage_->select(target.id, fileName);
      result.added.push_back(info(target));
    }
  }
  for (const std::string& machine : touched) events_->publish(api::MACHINES_CHANGED_EVENT, nlohmann::json(api::MachinesChangedData{machine}));
  return result;
}

api::MachinesListRomsResult MachineManager::listRoms(const api::MachinesListRomsParams& params) const {
  const Entry& target = entry(params.machine);
  if (!target.needsRom) throw shared::CoreError(api::ERROR_ROM_NOT_NEEDED, trf("{name} 不需要 ROM", {{"name", target.name}}));
  const auto selected = storage_->find(target.id);
  api::MachinesListRomsResult result;
  for (const api::StoredRom& stored : storage_->list(target.id)) {
    result.versions.push_back(api::RomVersion{stored.fileName, stored.size, labelOf(target, stored.fileName), selected && selected->fileName == stored.fileName});
  }
  return result;
}

api::MachinesSelectRomResult MachineManager::selectRom(const api::MachinesSelectRomParams& params) {
  const Entry& target = entry(params.machine);
  if (!target.needsRom) throw shared::CoreError(api::ERROR_ROM_NOT_NEEDED, trf("{name} 不需要 ROM", {{"name", target.name}}));
  if (!target.supported) throw shared::CoreError(api::ERROR_UNSUPPORTED, trf("{name} 暂未支持", {{"name", target.name}}));
  requireRomName(params.fileName);
  checkRom(target, storage_->loadFile(target.id, params.fileName));
  const auto previous = storage_->find(target.id);
  storage_->select(target.id, params.fileName);
  if (!previous || previous->fileName != params.fileName) events_->publish(api::MACHINES_CHANGED_EVENT, nlohmann::json(api::MachinesChangedData{target.id}));
  return api::MachinesSelectRomResult{info(target)};
}

api::MachinesRemoveRomResult MachineManager::removeRom(const api::MachinesRemoveRomParams& params) {
  const Entry& target = entry(params.machine);
  if (!target.needsRom) throw shared::CoreError(api::ERROR_ROM_NOT_NEEDED, trf("{name} 不需要 ROM", {{"name", target.name}}));
  const bool had = storage_->find(target.id).has_value();
  storage_->clearSelection(target.id);
  if (had) events_->publish(api::MACHINES_CHANGED_EVENT, nlohmann::json(api::MachinesChangedData{target.id}));
  return api::MachinesRemoveRomResult{info(target)};
}

std::optional<contracts::runtime::MachineRom> MachineManager::currentRom(const std::string& machine) const {
  const Entry& target = entry(machine);
  const auto stored = target.needsRom ? storage_->find(target.id) : std::nullopt;
  if (!stored) return std::nullopt;
  contracts::runtime::MachineRom result;
  result.rom = storage_->load(target.id);
  checkRom(target, result.rom);
  result.label = versionLabel(result.rom, stored->fileName, target.id, target.prgSize, target.optionalSize);
  return result;
}

api::MachinesBootResult MachineManager::boot(const api::MachinesBootParams& params) {
  const Entry& target = entry(params.machine);
  if (!target.needsRom) throw shared::CoreError(api::ERROR_CARTRIDGE_REQUIRED, trf("{name} 开机必须有 NES 文件，请改用打开卡带", {{"name", target.name}}));
  if (!target.supported) throw shared::CoreError(api::ERROR_UNSUPPORTED, trf("{name} 暂未支持", {{"name", target.name}}));
  if (!storage_->find(target.id)) throw shared::CoreError(api::ERROR_NO_ROM, trf("{name} 还没有添加 ROM，请先在“设置→机型与 ROM”里添加", {{"name", target.name}}));
  std::vector<std::uint8_t> rom = storage_->load(target.id);
  checkRom(target, rom);
  const std::string label = versionLabel(rom, storage_->find(target.id)->fileName, target.id, target.prgSize, target.optionalSize);
  const contracts::runtime::RuntimeState state = bootMachine(target, std::move(rom), label, false, params.powerOn.value_or(true), params.resume.value_or(true));
  return api::MachinesBootResult{info(target), state};
}

api::MachinesBootWithRomResult MachineManager::bootWithRom(const api::MachinesBootWithRomParams& params) {
  const Entry& target = entry(params.machine);
  if (!target.needsRom) throw shared::CoreError(api::ERROR_CARTRIDGE_REQUIRED, trf("{name} 开机必须有 NES 文件，请改用打开卡带", {{"name", target.name}}));
  if (!target.supported) throw shared::CoreError(api::ERROR_UNSUPPORTED, trf("{name} 暂未支持", {{"name", target.name}}));
  std::vector<std::uint8_t> rom = storage_->readSource(params.path);
  checkRom(target, rom);
  const std::string label = versionLabel(rom, baseName(params.path), target.id, target.prgSize, target.optionalSize);
  const contracts::runtime::RuntimeState state = bootMachine(target, std::move(rom), label, true, params.powerOn.value_or(true), params.resume.value_or(true));
  return api::MachinesBootWithRomResult{info(target), state};
}

contracts::runtime::RuntimeState MachineManager::bootMachine(const Entry& target, std::vector<std::uint8_t> rom, const std::string& label, bool fixedRom, bool powerOn, bool resume) {
  contracts::runtime::MachineBoot request;
  request.machine = target.id;
  request.rom = std::move(rom);
  request.romLabel = label;
  request.powerOn = powerOn;
  request.resume = resume;
  request.fixedRom = fixedRom;
  if (target.z80Card) {
    const auto found = z80Installed_.find(target.id);
    request.options.z80Card = found != z80Installed_.end() && found->second;
  }
  if (target.ramCard128) {
    const auto found = ramCard128Installed_.find(target.id);
    request.options.ramCard128 = found != ramCard128Installed_.end() && found->second;
  }
  return runtime_->bootMachine(std::move(request));
}

api::MachinesSetCardResult MachineManager::setCard(const api::MachinesSetCardParams& params) {
  const Entry& target = entry(params.machine);
  const bool isZ80 = params.card == "z80" && target.z80Card;
  const bool isRam128 = params.card == "ram128" && target.ramCard128;
  if (!isZ80 && !isRam128) throw shared::CoreError(api::ERROR_CARD_UNSUPPORTED, trf("{name} 没有这种扩展卡", {{"name", target.name}}));
  (isZ80 ? z80Installed_ : ramCard128Installed_)[target.id] = params.installed;
  events_->publish(api::MACHINES_CHANGED_EVENT, nlohmann::json(api::MachinesChangedData{target.id}));
  return api::MachinesSetCardResult{info(target)};
}

}  // namespace ember::logic::machines
