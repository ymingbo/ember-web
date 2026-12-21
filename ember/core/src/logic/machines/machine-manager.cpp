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
/** 八通 BT-686：512K 的内置 ROM（旧主板），或再接 512K 内置系统的 1MB BT040（新主板）。 */
constexpr std::size_t BT686_PRG_SIZE = 512 * 1024;
/** PEC-9588 只接受系统汉字卡；PEC-9388 只接受 256KB 的带保护原版：整个 ROM 文件的 CRC-32。 */
constexpr std::size_t PYRAMID_9388_PRG_SIZE = 256 * 1024;
constexpr std::uint32_t PEC9588_SYSTEM_CARD_CRC = 0x8E6B53DAU;
constexpr std::uint32_t PEC9388_PROTECTED_CRC = 0xF1371ED2U;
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

/** ROM 卡文件的大小上限：4MB。 */
constexpr std::size_t MAX_CARD_SIZE = 4 * 1024 * 1024;

/** ROM 卡文件的文件名必须以 .rom 结尾（不分大小写）。 */
void requireCardName(const std::string& fileName) {
  std::string extension = fileName.size() >= 4 ? fileName.substr(fileName.size() - 4) : std::string();
  std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
  if (extension != ".rom") throw shared::CoreError(api::ERROR_CARD_FILE_INVALID, trf("ROM 卡文件的扩展名必须是 .rom：{fileName}", {{"fileName", fileName}}));
}

/** 内置卡在界面上的名称。 */
std::string builtinCardName(const std::string& id) {
  if (id == contracts::hardware::CARD_PRINTER) return tr("打印机接口卡");
  if (id == contracts::hardware::CARD_DISK2) return tr("Disk II 接口卡");
  if (id == contracts::hardware::CARD_Z80) return tr("Z80 卡");
  if (id == contracts::hardware::CARD_RAM128) return tr("128K 汉卡");
  if (id == contracts::hardware::CARD_MEMORY128) return tr("128K 内存卡");
  return id;
}

api::SlotCardInfo builtinCardInfo(const std::string& id) { return api::SlotCardInfo{"builtin", id, builtinCardName(id), std::nullopt}; }

api::SlotCardInfo romCardInfo(const std::string& file) { return api::SlotCardInfo{"rom", std::string(contracts::hardware::CARD_ROM), file, file}; }

/** 读卡目录里的文件：读档时按存档记下的文件名把 ROM 卡放回槽里。 */
class StorageCardSource final : public contracts::hardware::CardRomSource {
 public:
  StorageCardSource(std::shared_ptr<api::RomStorage> storage, std::string machine) : storage_(std::move(storage)), machine_(std::move(machine)) {}

  [[nodiscard]] std::optional<std::vector<std::uint8_t>> load(const std::string& file) const override {
    try {
      return storage_->loadCard(machine_, file);
    } catch (const shared::CoreError&) {
      return std::nullopt;
    }
  }

 private:
  std::shared_ptr<api::RomStorage> storage_;
  std::string machine_;
};

}  // namespace

MachineManager::MachineManager(std::shared_ptr<api::RomStorage> storage, std::shared_ptr<contracts::runtime::RuntimeService> runtime, std::shared_ptr<platform::EventSink> events)
    : storage_(std::move(storage)),
      runtime_(std::move(runtime)),
      events_(std::move(events)),
      entries_(makeEntries()) {}

std::vector<MachineManager::Entry> MachineManager::makeEntries() {
  // 苹果 II 类机型有 7 个槽，中华学习机 1 个；金字塔的槽只接受 ROM 卡。
  const auto appleSlots = [] { return std::vector<SlotDef>(7, SlotDef{{"printer", "disk2", "z80", "ram128"}, false}); };
  const auto cecSlots = [] { return std::vector<SlotDef>(1, SlotDef{{"printer", "z80", "ram128"}, false}); };
  const auto romSlots = [](std::size_t count) { return std::vector<SlotDef>(count, SlotDef{{}, true}); };
  std::vector<Entry> entries = {{"fc", tr("经典 FC"), false, true, 0},
               {"sb97", tr("小霸王 97"), true, true, SB97_PRG_SIZE},
               {"sb2000", tr("小霸王 2000"), true, true, SB2000_PRG_SIZE},
               {"bbg1", tr("步步高 软驱一号"), true, true, BBG1_PRG_SIZE, 0, {}, true},
               {"bbg98", tr("步步高 98"), true, true, BBG98_PRG_SIZE, 0, {}, true},
               {"pec9588", tr("金字塔 PEC-9588"), true, true, PYRAMID_PRG_SIZE, 0, romSlots(2), false, {}, {PEC9588_SYSTEM_CARD_CRC}, 2},
               {"pec9388", tr("金字塔 PEC-9388"), true, true, PYRAMID_9388_PRG_SIZE, 0, romSlots(2), false, {}, {PEC9388_PROTECTED_CRC}, 2},
               {"pec586", tr("金字塔 PEC-586(686)"), true, true, PYRAMID_PRG_SIZE},
               {"yuxingc", tr("裕兴 C 型"), true, true, YUXING_PRG_SIZE},
               {"yuxingd", tr("裕兴 D 型"), true, true, YUXING_PRG_SIZE},
               {"yuxing98", tr("裕兴 98 型"), true, true, YUXING_PRG_SIZE},
               {"yuxingf", tr("裕兴 F 型"), true, true, YUXING_PRG_SIZE},
               {"bung", tr("邦谷"), true, true, BUNG_PRG_SIZE, BUNG_KW_EXTRA_SIZE},
               {"bt686", tr("八通 BT-686"), true, true, BT686_PRG_SIZE, BT686_PRG_SIZE, std::vector<SlotDef>(2, SlotDef{{"memory128"}, true}), false, {{3, "memory128"}}, {}, 2},
               {"cec1", tr("中华学习机 CEC-I"), true, true, CEC_PRG_SIZE, CEC_LIBRARY_SIZE, cecSlots(), true, {{1, "printer"}}},
               {"cece", tr("中华学习机 CEC-E"), true, true, CEC_PRG_SIZE, CEC_LIBRARY_SIZE, cecSlots(), true, {{1, "printer"}}},
               {"cec2000", tr("中华学习机 CEC-2000"), true, true, CEC_PRG_SIZE, CEC_LIBRARY_SIZE, cecSlots(), true, {{1, "printer"}}},
               {"apple2", tr("苹果 II"), true, true, APPLE2_PRG_SIZE, 0, appleSlots(), true, {{1, "printer"}, {6, "disk2"}}},
               {"apple2plus", tr("苹果 II+"), true, true, APPLE2_PRG_SIZE, 0, appleSlots(), true, {{1, "printer"}, {6, "disk2"}}},
               {"apple2e", tr("苹果 IIe"), true, true, APPLE2E_PRG_SIZE, 0, appleSlots(), true, {{1, "printer"}, {6, "disk2"}}},
               {"apple2ee", tr("苹果 IIe（增强版）"), true, true, APPLE2E_PRG_SIZE, 0, appleSlots(), true, {{1, "printer"}, {6, "disk2"}}}};
  for (Entry& item : entries) item.ports = makePorts(item.id);
  return entries;
}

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
  result.expansionSlots = static_cast<std::int64_t>(item.slots.size());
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
  if (!item.requiredCrcs.empty() && std::find(item.requiredCrcs.begin(), item.requiredCrcs.end(), shared::crc32(file)) == item.requiredCrcs.end()) {
    throw shared::CoreError(api::ERROR_ROM_INVALID, trf("{name} 只支持指定的 ROM，这个文件不是", {{"name", item.name}}));
  }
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

std::size_t MachineManager::removeUnsupportedRoms() {
  std::size_t removed = 0;
  for (const Entry& item : entries_) {
    if (!item.needsRom) continue;
    try {
      const auto selected = storage_->find(item.id);
      std::vector<std::string> kept;
      bool selectedRemoved = false;
      for (const api::StoredRom& stored : storage_->list(item.id)) {
        bool unsupported = false;
        try {
          checkRom(item, storage_->loadFile(item.id, stored.fileName));
        } catch (const shared::CoreError& error) {
          // 读不出的文件不能确定是否合格，保留
          unsupported = error.code() == api::ERROR_ROM_INVALID;
        }
        if (!unsupported) {
          kept.push_back(stored.fileName);
          continue;
        }
        storage_->remove(item.id, stored.fileName);
        ++removed;
        if (selected && selected->fileName == stored.fileName) selectedRemoved = true;
      }
      if (selectedRemoved && !kept.empty()) storage_->select(item.id, kept.front());
    } catch (const shared::CoreError&) {
      // 清理是尽力而为：这个机型的目录读写失败时留到下次启动，不影响其他机型与启动
    }
  }
  return removed;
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
  const BootOutcome outcome = bootMachine(target, std::move(rom), label, false, params.powerOn.value_or(true), params.resume.value_or(true));
  return api::MachinesBootResult{info(target), outcome.state, outcome.missingCards};
}

api::MachinesBootWithRomResult MachineManager::bootWithRom(const api::MachinesBootWithRomParams& params) {
  const Entry& target = entry(params.machine);
  if (!target.needsRom) throw shared::CoreError(api::ERROR_CARTRIDGE_REQUIRED, trf("{name} 开机必须有 NES 文件，请改用打开卡带", {{"name", target.name}}));
  if (!target.supported) throw shared::CoreError(api::ERROR_UNSUPPORTED, trf("{name} 暂未支持", {{"name", target.name}}));
  std::vector<std::uint8_t> rom = storage_->readSource(params.path);
  checkRom(target, rom);
  const std::string label = versionLabel(rom, baseName(params.path), target.id, target.prgSize, target.optionalSize);
  const BootOutcome outcome = bootMachine(target, std::move(rom), label, true, params.powerOn.value_or(true), params.resume.value_or(true));
  return api::MachinesBootWithRomResult{info(target), outcome.state, outcome.missingCards};
}

MachineManager::BootOutcome MachineManager::bootMachine(const Entry& target, std::vector<std::uint8_t> rom, const std::string& label, bool fixedRom, bool powerOn, bool resume) {
  contracts::runtime::MachineBoot request;
  request.machine = target.id;
  request.rom = std::move(rom);
  request.romLabel = label;
  request.powerOn = powerOn;
  request.resume = resume;
  request.fixedRom = fixedRom;
  if (!target.ports.empty()) request.options.ports = portConfigOf(target);
  BootOutcome outcome;
  if (!target.slots.empty()) {
    // ROM 卡的内容在开机时从卡目录读出；文件不在的槽按空槽开机，并从记住的槽位里去掉。
    contracts::hardware::SlotCardConfig config;
    config.source = std::make_shared<StorageCardSource>(storage_, target.id);
    std::vector<contracts::hardware::SlotCard> remembered;
    for (contracts::hardware::SlotCard card : cardsOf(target)) {
      if (card.card == contracts::hardware::CARD_ROM) {
        try {
          card.rom = storage_->loadCard(target.id, card.file);
        } catch (const shared::CoreError& error) {
          if (error.code() != api::ERROR_CARD_FILE_MISSING) throw;
          outcome.missingCards.push_back(api::MissingCard{static_cast<std::int64_t>(card.slot), card.file});
          continue;
        }
      }
      remembered.push_back(card);
      config.cards.push_back(std::move(card));
    }
    request.options.slots = std::move(config);
    outcome.state = runtime_->bootMachine(std::move(request));
    if (!outcome.missingCards.empty()) {
      for (contracts::hardware::SlotCard& card : remembered) card.rom.clear();
      slotCards_[target.id] = std::move(remembered);
      events_->publish(api::MACHINES_CHANGED_EVENT, nlohmann::json(api::MachinesChangedData{target.id}));
    }
    return outcome;
  }
  outcome.state = runtime_->bootMachine(std::move(request));
  return outcome;
}

std::vector<contracts::hardware::SlotCard> MachineManager::cardsOf(const Entry& item) const {
  if (const auto found = slotCards_.find(item.id); found != slotCards_.end()) return found->second;
  std::vector<contracts::hardware::SlotCard> cards;
  for (const DefaultCard& card : item.defaultCards) cards.push_back({card.slot, card.card, {}, {}});
  return cards;
}

const MachineManager::SlotDef& MachineManager::slotOf(const Entry& item, std::int64_t slot) {
  const std::int64_t index = slot - static_cast<std::int64_t>(item.firstSlot);
  if (index < 0 || index >= static_cast<std::int64_t>(item.slots.size())) {
    throw shared::CoreError(api::ERROR_NO_SUCH_SLOT, trf("{name} 没有槽 {slot}", {{"name", item.name}, {"slot", slot}}));
  }
  return item.slots[static_cast<std::size_t>(index)];
}

std::vector<api::SlotInfo> MachineManager::slotsOf(const Entry& item) const {
  std::vector<api::SlotInfo> result;
  if (item.slots.empty()) return result;
  const std::vector<contracts::hardware::SlotCard> cards = cardsOf(item);
  const bool anyRomSlot = std::any_of(item.slots.begin(), item.slots.end(), [](const SlotDef& slot) { return slot.romCards; });
  const std::vector<api::StoredRom> files = anyRomSlot ? storage_->listCards(item.id) : std::vector<api::StoredRom>{};
  for (std::size_t index = 0; index < item.slots.size(); ++index) {
    const SlotDef& definition = item.slots[index];
    api::SlotInfo slot;
    slot.slot = static_cast<std::int64_t>(index + item.firstSlot);
    slot.acceptsRomCards = definition.romCards;
    for (const contracts::hardware::SlotCard& card : cards) {
      if (card.slot == index + item.firstSlot) slot.card = card.card == contracts::hardware::CARD_ROM ? romCardInfo(card.file) : builtinCardInfo(card.card);
    }
    for (const std::string& id : definition.cards) slot.choices.push_back(builtinCardInfo(id));
    if (definition.romCards) {
      for (const api::StoredRom& file : files) slot.choices.push_back(romCardInfo(file.fileName));
    }
    result.push_back(std::move(slot));
  }
  return result;
}

void MachineManager::place(const Entry& item, contracts::hardware::SlotCard card) {
  std::vector<contracts::hardware::SlotCard> cards = cardsOf(item);
  // 一个槽只插一张卡，一张卡只插在一个槽里。
  cards.erase(std::remove_if(cards.begin(), cards.end(), [&card](const contracts::hardware::SlotCard& other) { return other.slot == card.slot || (other.card == card.card && other.file == card.file); }), cards.end());
  cards.push_back(std::move(card));
  std::sort(cards.begin(), cards.end(), [](const contracts::hardware::SlotCard& left, const contracts::hardware::SlotCard& right) { return left.slot < right.slot; });
  slotCards_[item.id] = std::move(cards);
  events_->publish(api::MACHINES_CHANGED_EVENT, nlohmann::json(api::MachinesChangedData{item.id}));
}

api::MachinesListSlotsResult MachineManager::listSlots(const api::MachinesListSlotsParams& params) const { return api::MachinesListSlotsResult{slotsOf(entry(params.machine))}; }

api::MachinesInsertCardResult MachineManager::insertCard(const api::MachinesInsertCardParams& params) {
  const Entry& target = entry(params.machine);
  const SlotDef& definition = slotOf(target, params.slot);
  if (params.card.has_value() == params.file.has_value()) throw shared::CoreError(api::ERROR_CARD_NOT_ALLOWED, tr("card 与 file 必须恰有一个"));
  contracts::hardware::SlotCard card;
  card.slot = static_cast<unsigned>(params.slot);
  if (params.card.has_value()) {
    if (std::find(definition.cards.begin(), definition.cards.end(), *params.card) == definition.cards.end()) {
      throw shared::CoreError(api::ERROR_CARD_NOT_ALLOWED, trf("{name} 的槽 {slot} 插不了这张卡：{card}", {{"name", target.name}, {"slot", params.slot}, {"card", *params.card}}));
    }
    card.card = *params.card;
  } else {
    if (!definition.romCards) throw shared::CoreError(api::ERROR_CARD_NOT_ALLOWED, trf("{name} 的槽 {slot} 不接受 ROM 卡", {{"name", target.name}, {"slot", params.slot}}));
    const std::vector<api::StoredRom> files = storage_->listCards(target.id);
    if (std::none_of(files.begin(), files.end(), [&params](const api::StoredRom& stored) { return stored.fileName == *params.file; })) {
      throw shared::CoreError(api::ERROR_CARD_FILE_MISSING, trf("这个机型的卡目录里没有 {fileName}", {{"fileName", *params.file}}));
    }
    card.card = std::string(contracts::hardware::CARD_ROM);
    card.file = *params.file;
  }
  place(target, std::move(card));
  return api::MachinesInsertCardResult{slotsOf(target)};
}

api::MachinesImportCardRomResult MachineManager::importCardRom(const api::MachinesImportCardRomParams& params) {
  const Entry& target = entry(params.machine);
  const SlotDef& definition = slotOf(target, params.slot);
  if (!definition.romCards) throw shared::CoreError(api::ERROR_CARD_NOT_ALLOWED, trf("{name} 的槽 {slot} 不接受 ROM 卡", {{"name", target.name}, {"slot", params.slot}}));
  const std::string fileName = baseName(params.path);
  requireCardName(fileName);
  const std::vector<std::uint8_t> bytes = storage_->readSource(params.path);
  if (bytes.empty() || bytes.size() > MAX_CARD_SIZE) {
    throw shared::CoreError(api::ERROR_CARD_FILE_INVALID, trf("ROM 卡文件的大小必须在 1 字节到 {limit}KB 之间，这个文件是 {size} 字节", {{"limit", MAX_CARD_SIZE / 1024}, {"size", bytes.size()}}));
  }
  storage_->storeCard(target.id, fileName, bytes);
  contracts::hardware::SlotCard card;
  card.slot = static_cast<unsigned>(params.slot);
  card.card = std::string(contracts::hardware::CARD_ROM);
  card.file = fileName;
  place(target, std::move(card));
  return api::MachinesImportCardRomResult{slotsOf(target)};
}

api::MachinesRemoveCardResult MachineManager::removeCard(const api::MachinesRemoveCardParams& params) {
  const Entry& target = entry(params.machine);
  slotOf(target, params.slot);
  std::vector<contracts::hardware::SlotCard> cards = cardsOf(target);
  const auto removed = std::remove_if(cards.begin(), cards.end(), [&params](const contracts::hardware::SlotCard& card) { return card.slot == static_cast<unsigned>(params.slot); });
  if (removed != cards.end()) {
    cards.erase(removed, cards.end());
    slotCards_[target.id] = std::move(cards);
    events_->publish(api::MACHINES_CHANGED_EVENT, nlohmann::json(api::MachinesChangedData{target.id}));
  }
  return api::MachinesRemoveCardResult{slotsOf(target)};
}

namespace hw = contracts::hardware;

/**
 * 各机型的端口表（docs/15-端口.md 第 2 节）：选项的第一项是默认接法；经典 FC 的两个手柄口只能接手柄。
 * 裕兴的手柄口 1、2 都可以接鼠标，手柄口 2 还可以接调制解调器；打印机接在并口上
 * （就绪线与手柄 1 的数据线在 $4016 的不同位上共线，不占手柄口）。
 * 步步高的鼠标插在 15 针的手柄口 2 上（占用它），它的 9 针串口从来没有产品接过，不做成端口。
 * 步步高默认手柄口 2 接鼠标；裕兴默认手柄口 1 接鼠标、口 2 接手柄。
 */
std::vector<MachineManager::PortDef> MachineManager::makePorts(const std::string& id) {
  const auto text = [](std::string_view value) { return std::string(value); };
  const std::vector<std::string> padOnly{text(hw::DEVICE_JOYPAD)};
  const std::vector<std::string> pad{text(hw::DEVICE_JOYPAD), text(hw::DEVICE_NONE)};
  /* 裕兴默认口 1 接鼠标、口 2 接手柄：主菜单固定读口 1，要在口 2 用鼠标得在主菜单按 F11 在系统设置里选口 2。 */
  const std::vector<std::string> yuxingPad1{text(hw::DEVICE_MOUSE), text(hw::DEVICE_JOYPAD), text(hw::DEVICE_NONE)};
  const std::vector<std::string> yuxingPad2{text(hw::DEVICE_JOYPAD), text(hw::DEVICE_MOUSE), text(hw::DEVICE_MODEM), text(hw::DEVICE_NONE)};
  const std::vector<std::string> bbgPad2{text(hw::DEVICE_MOUSE), text(hw::DEVICE_JOYPAD), text(hw::DEVICE_NONE)};
  const std::vector<std::string> printer{text(hw::DEVICE_PRINTER), text(hw::DEVICE_NONE)};
  /* 步步高并口可接 PC 通讯电缆：把电脑上的一个目录共享成学习机的一个盘（docs/15-端口.md）。 */
  const std::vector<std::string> bbgParallel{text(hw::DEVICE_PRINTER), text(hw::DEVICE_PCLINK), text(hw::DEVICE_NONE)};
  const std::vector<std::string> serialMouse{text(hw::DEVICE_MOUSE), text(hw::DEVICE_NONE)};
  const auto port = [&text](std::string_view name, const std::vector<std::string>& choices) { return PortDef{text(name), choices}; };
  if (id == "fc") return {port(hw::PORT_PAD1, padOnly), port(hw::PORT_PAD2, padOnly)};
  if (id == "sb97" || id == "bung") return {port(hw::PORT_PAD1, pad), port(hw::PORT_PAD2, pad), port(hw::PORT_PARALLEL, printer)};
  if (id == "bbg1" || id == "bbg98") return {port(hw::PORT_PAD1, pad), port(hw::PORT_PAD2, bbgPad2), port(hw::PORT_PARALLEL, bbgParallel)};
  if (id == "sb2000") return {port(hw::PORT_PAD1, pad), port(hw::PORT_PAD2, pad), port(hw::PORT_PARALLEL, printer), port(hw::PORT_SERIAL, serialMouse)};
  if (id == "pec9588" || id == "pec9388" || id == "pec586") return {port(hw::PORT_PAD1, pad), port(hw::PORT_PAD2, pad), port(hw::PORT_PARALLEL, printer)};
  if (id == "bt686") {
    PortDef parallel = port(hw::PORT_PARALLEL, printer);
    parallel.occupiesWithPrinter = text(hw::PORT_PAD2);
    return {port(hw::PORT_PAD1, pad), port(hw::PORT_PAD2, pad), std::move(parallel)};
  }
  if (id == "yuxingc" || id == "yuxingd" || id == "yuxing98" || id == "yuxingf") {
    return {port(hw::PORT_PAD1, yuxingPad1), port(hw::PORT_PAD2, yuxingPad2), port(hw::PORT_PARALLEL, printer)};
  }
  if (id == "cec1" || id == "cece" || id == "cec2000" || id == "apple2" || id == "apple2plus" || id == "apple2e" || id == "apple2ee") {
    PortDef parallel = port(hw::PORT_PARALLEL, printer);
    parallel.requiresCard = text(hw::CARD_PRINTER);
    return {port(hw::PORT_PAD1, pad), std::move(parallel)};
  }
  return {};
}

hw::PortConfig MachineManager::portConfigOf(const Entry& item) const {
  // 正在运行的机型以运行服务里的端口配置为准：读档会把端口接回存档里的设备，记着的配置要跟着变，重新开机才沿用
  const auto status = runtime_->status();
  if (status.machine.has_value() && *status.machine == item.id) {
    hw::PortConfig running = runtime_->portConfig();
    if (!running.empty()) {
      portDevices_[item.id] = running;
      return running;
    }
  }
  const auto remembered = portDevices_.find(item.id);
  hw::PortConfig config;
  for (const PortDef& def : item.ports) {
    std::string device = def.choices.front();
    if (remembered != portDevices_.end()) {
      for (const hw::PortAssignment& assignment : remembered->second) {
        if (assignment.port == def.port) device = assignment.device;
      }
    }
    config.push_back(hw::PortAssignment{def.port, std::move(device)});
  }
  return config;
}

bool MachineManager::portAvailable(const Entry& item, const PortDef& port) const {
  if (port.requiresCard.empty()) return true;
  const std::vector<hw::SlotCard> cards = cardsOf(item);
  return std::any_of(cards.begin(), cards.end(), [&port](const hw::SlotCard& card) { return card.card == port.requiresCard; });
}

std::vector<api::PortInfo> MachineManager::portsOf(const Entry& item) const {
  const hw::PortConfig config = portConfigOf(item);
  const auto deviceOf = [&config](const std::string& port) {
    for (const hw::PortAssignment& assignment : config) {
      if (assignment.port == port) return assignment.device;
    }
    return std::string(hw::DEVICE_NONE);
  };
  std::vector<api::PortInfo> result;
  for (const PortDef& def : item.ports) {
    if (!portAvailable(item, def)) continue;
    api::PortInfo info;
    info.port = def.port;
    info.device = deviceOf(def.port);
    info.choices = def.choices;
    for (const PortDef& other : item.ports) {
      if (other.occupiesWithPrinter == def.port && portAvailable(item, other) && deviceOf(other.port) == hw::DEVICE_PRINTER) info.occupiedBy = other.port;
    }
    result.push_back(std::move(info));
  }
  return result;
}

api::MachinesListPortsResult MachineManager::listPorts(const api::MachinesListPortsParams& params) const { return api::MachinesListPortsResult{portsOf(entry(params.machine))}; }

/**
 * 鼠标、打印机、调制解调器同一时刻只接在一个端口上：接到另一个端口时，原来的端口回到它的默认设备；
 * 正在运行这个机型时，变了的端口都立即交给运行服务。
 */
api::MachinesSetPortDeviceResult MachineManager::setPortDevice(const api::MachinesSetPortDeviceParams& params) {
  const Entry& target = entry(params.machine);
  const auto found = std::find_if(target.ports.begin(), target.ports.end(), [&params](const PortDef& def) { return def.port == params.port; });
  if (found == target.ports.end() || !portAvailable(target, *found)) {
    throw shared::CoreError(api::ERROR_NO_SUCH_PORT, trf("{name} 没有这个端口：{port}", {{"name", target.name}, {"port", params.port}}));
  }
  const PortDef& def = *found;
  if (std::find(def.choices.begin(), def.choices.end(), params.device) == def.choices.end()) {
    throw shared::CoreError(api::ERROR_PORT_DEVICE_NOT_ALLOWED, trf("{name} 的这个端口接不了这个设备：{device}", {{"name", target.name}, {"device", params.device}}));
  }
  hw::PortConfig config = portConfigOf(target);
  const auto deviceIn = [&config](const std::string& port) -> std::string& {
    for (hw::PortAssignment& assignment : config) {
      if (assignment.port == port) return assignment.device;
    }
    throw shared::CoreError(api::ERROR_NO_SUCH_PORT, tr("没有这个端口"));
  };
  for (const PortDef& other : target.ports) {
    if (other.occupiesWithPrinter == def.port && portAvailable(target, other) && deviceIn(other.port) == hw::DEVICE_PRINTER) {
      throw shared::CoreError(api::ERROR_PORT_DEVICE_NOT_ALLOWED, trf("{name} 的这个端口被打印机占用，不能换设备", {{"name", target.name}}));
    }
  }
  std::vector<hw::PortAssignment> changed;
  std::string& current = deviceIn(def.port);
  if (current != params.device) {
    current = params.device;
    changed.push_back(hw::PortAssignment{def.port, params.device});
    const bool exclusive = params.device == hw::DEVICE_MOUSE || params.device == hw::DEVICE_PRINTER || params.device == hw::DEVICE_MODEM;
    if (exclusive) {
      for (const PortDef& other : target.ports) {
        if (other.port == def.port) continue;
        std::string& otherDevice = deviceIn(other.port);
        if (otherDevice != params.device) continue;
        /* 原来的口回到第一个不是这种设备的选项（默认接鼠标时不能回鼠标自己）。 */
        for (const std::string& choice : other.choices) {
          if (choice == params.device) continue;
          otherDevice = choice;
          break;
        }
        changed.push_back(hw::PortAssignment{other.port, otherDevice});
      }
    }
  }
  if (changed.empty()) return api::MachinesSetPortDeviceResult{portsOf(target)};
  portDevices_[target.id] = std::move(config);
  const auto status = runtime_->status();
  if (status.machine.has_value() && *status.machine == target.id) {
    for (const hw::PortAssignment& assignment : changed) runtime_->setPortDevice(assignment.port, assignment.device);
  }
  std::vector<api::PortInfo> ports = portsOf(target);
  events_->publish(api::MACHINES_PORTS_CHANGED_EVENT, nlohmann::json(api::MachinesPortsChangedData{target.id, ports}));
  return api::MachinesSetPortDeviceResult{std::move(ports)};
}

}  // namespace ember::logic::machines
