/*
 * ------------------------------------------------------------------------
 * 名称：apple-slots.cpp
 * 说明：苹果类扩展槽的槽位表的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-13
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/common/apple-slots.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "bootstrap/hardware/debug/cpu-debug-kit.hpp"
#include "bootstrap/machines/common/disk2-card.hpp"
#include "bootstrap/machines/common/printer-card.hpp"
#include "bootstrap/machines/common/ram-card.hpp"
#include "bootstrap/machines/common/z80-card.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

/** 卡的名字，调试说明用。 */
std::string cardName(std::string_view id) {
  if (id == hw::CARD_PRINTER) return "打印机接口卡";
  if (id == hw::CARD_DISK2) return "Disk II 接口卡";
  if (id == hw::CARD_Z80) return "Z80 卡";
  if (id == hw::CARD_RAM128) return "汉卡";
  return std::string(id);
}

/** 调试空间 slotN.ram 或 slotN.rom 的名字拆成槽号与是否 RAM；不是这种名字时槽号为 0。 */
struct SpaceName {
  unsigned slot{0};
  bool ram{false};
};

SpaceName parseSpace(std::string_view space) {
  if (space.size() != 9 || space.substr(0, 4) != "slot" || space[4] < '1' || space[4] > '7') return {};
  const std::string_view kind = space.substr(5);
  if (kind != ".ram" && kind != ".rom") return {};
  return {static_cast<unsigned>(space[4] - '0'), kind == ".ram"};
}

}  // namespace

hw::SlotCardConfig defaultAppleCards() {
  hw::SlotCardConfig config;
  config.cards.push_back({1, std::string(hw::CARD_PRINTER), {}, {}});
  config.cards.push_back({6, std::string(hw::CARD_DISK2), {}, {}});
  return config;
}

hw::SlotCardConfig defaultCecCards() {
  hw::SlotCardConfig config;
  config.cards.push_back({1, std::string(hw::CARD_PRINTER), {}, {}});
  return config;
}

AppleSlots::AppleSlots(unsigned slotCount, AppleCardContext context) : slotCount_(slotCount), context_(std::move(context)) {}

std::unique_ptr<ExpansionCard> AppleSlots::build(std::string_view id, unsigned slot) const {
  if (id == hw::CARD_PRINTER && context_.printer) return std::make_unique<PrinterCard>(slot, context_.parallel);
  if (id == hw::CARD_DISK2 && context_.disk != nullptr && context_.bootProm != nullptr) return std::make_unique<Disk2Card>(slot, *context_.disk, *context_.bootProm);
  if (id == hw::CARD_Z80) return std::make_unique<Z80Card>(context_.bus, context_.clock, slot, context_.z80TicksPerTState);
  if (id == hw::CARD_RAM128) return std::make_unique<RamCard128>(slot);
  return nullptr;
}

void AppleSlots::refresh() {
  z80_ = nullptr;
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr && cards_[slot]->id() == hw::CARD_Z80) z80_ = static_cast<Z80Card*>(cards_[slot].get());
  }
}

void AppleSlots::apply(const hw::SlotCardConfig& config) {
  for (const hw::SlotCard& entry : config.cards) {
    if (entry.slot < 1 || entry.slot > slotCount_) {
      throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "这个机型没有槽 " + std::to_string(entry.slot));
    }
    if (cards_[entry.slot] != nullptr) {
      throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "槽 " + std::to_string(entry.slot) + " 已经插了一张卡");
    }
    std::unique_ptr<ExpansionCard> card = build(entry.card, entry.slot);
    if (card == nullptr) {
      throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "这个机型的槽 " + std::to_string(entry.slot) + " 插不了卡：" + entry.card);
    }
    cards_[entry.slot] = std::move(card);
  }
  refresh();
}

ExpansionCard* AppleSlots::highDriver() const {
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr && cards_[slot]->drivesHighRead()) return cards_[slot].get();
  }
  return nullptr;
}

void AppleSlots::writeHigh(std::uint16_t address, std::uint8_t value) const {
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr && cards_[slot]->writesHigh()) cards_[slot]->writeHigh(address, value);
  }
}

void AppleSlots::powerOn() const {
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr) cards_[slot]->powerOn();
  }
}

void AppleSlots::reset() const {
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr) cards_[slot]->reset();
  }
}

void AppleSlots::discardPrinterOutput() const {
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr && cards_[slot]->id() == hw::CARD_PRINTER) cards_[slot]->powerOn();
  }
}

std::vector<std::string_view> AppleSlots::ids() const {
  std::vector<std::string_view> result(slotCount_ + 1);
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr) result[slot] = cards_[slot]->id();
  }
  return result;
}

void AppleSlots::appendSpaces(std::vector<hw::MemorySpace>& spaces) const {
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    ExpansionCard* card = cards_[slot].get();
    if (card == nullptr) continue;
    const std::string prefix = "slot" + std::to_string(slot);
    const std::string name = "槽 " + std::to_string(slot) + " 的" + cardName(card->id());
    if (!card->ram().empty()) spaces.push_back({prefix + ".ram", name + "的内存", card->ram().size(), true});
    if (!card->rom().empty()) spaces.push_back({prefix + ".rom", name + "的引导 PROM，只读", card->rom().size(), false});
  }
}

bool AppleSlots::readSpace(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) const {
  const SpaceName name = parseSpace(space);
  ExpansionCard* card = name.slot != 0 ? this->card(name.slot) : nullptr;
  if (card == nullptr) return false;
  const std::span<const std::uint8_t> bytes = name.ram ? std::span<const std::uint8_t>(card->ram()) : card->rom();
  if (bytes.empty()) return false;
  debugging::checkRange(space, bytes.size(), address, out.size());
  std::copy_n(bytes.begin() + address, out.size(), out.begin());
  return true;
}

bool AppleSlots::writeSpace(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) const {
  const SpaceName name = parseSpace(space);
  ExpansionCard* card = name.slot != 0 ? this->card(name.slot) : nullptr;
  if (card == nullptr) return false;
  if (!name.ram) {
    if (card->rom().empty()) return false;
    throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 " + std::string(space) + " 是只读的");
  }
  const std::span<std::uint8_t> target = card->ram();
  if (target.empty()) return false;
  debugging::checkRange(space, target.size(), address, bytes.size());
  std::copy(bytes.begin(), bytes.end(), target.begin() + address);
  return true;
}

hw::AddressTarget AppleSlots::describeSlotRom(unsigned slot, std::size_t offset) const {
  const ExpansionCard* card = this->card(slot);
  const std::string name = "槽 " + std::to_string(slot) + " 的" + (card != nullptr ? cardName(card->id()) : std::string("卡"));
  if (card != nullptr && !card->rom().empty()) return {"rom", "slot" + std::to_string(slot) + ".rom", offset, name + "的引导 PROM"};
  return {"none", "", 0, name + "的槽 ROM 区（驱动程序与状态寄存器）"};
}

hw::AddressTarget AppleSlots::describeHigh(unsigned slot, std::uint16_t address) const {
  const ExpansionCard* card = this->card(slot);
  const std::string name = "槽 " + std::to_string(slot) + " 的" + (card != nullptr ? cardName(card->id()) : std::string("卡"));
  if (card != nullptr && card->id() == hw::CARD_RAM128) {
    return {"ram", "slot" + std::to_string(slot) + ".ram", static_cast<const RamCard128*>(card)->offset(address), name + "的内存"};
  }
  return {"none", "", 0, name};
}

void AppleSlots::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("SLOT"));
  out.u8(static_cast<std::uint8_t>(slotCount_));
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    out.text(cards_[slot] != nullptr ? std::string(cards_[slot]->id()) : std::string());
  }
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr) cards_[slot]->saveState(out);
  }
}

void AppleSlots::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("SLOT"));
  if (in.u8() != slotCount_) throw hw::StateReader::corrupt("存档的扩展槽数与这个机型不同");
  std::array<std::unique_ptr<ExpansionCard>, MAX_SLOTS + 1> loaded;
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    const std::string id = in.text();
    if (id.empty()) continue;
    if (cards_[slot] != nullptr && cards_[slot]->id() == id) {
      loaded[slot] = std::move(cards_[slot]);
      continue;
    }
    loaded[slot] = build(id, slot);
    if (loaded[slot] == nullptr) throw hw::StateReader::corrupt("存档里槽 " + std::to_string(slot) + " 的卡这个机型插不了：" + id);
  }
  cards_ = std::move(loaded);
  refresh();
  for (unsigned slot = 1; slot <= slotCount_; ++slot) {
    if (cards_[slot] != nullptr) cards_[slot]->loadState(in);
  }
}

}  // namespace ember::bootstrap
