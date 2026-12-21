/*
 * ------------------------------------------------------------------------
 * 名称：z80-card.cpp
 * 说明：Z80 协处理卡的实现：地址映射、主时钟换算、活动 CPU 翻转。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/common/z80-card.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

Z80Card::Z80Card(hw::CpuBus& bus, hw::Clock& clock, unsigned slot, hw::MasterTime ticksPerTState)
    : ExpansionCard(slot), bus_(bus), clock_(clock), ticksPerTState_(ticksPerTState), z80_(*this) {
  z80_.setYield([this] { return !active_; });
}

void Z80Card::reset() {
  active_ = false;
  firstBoot_ = true;
  z80_.reset();
}

void Z80Card::toggle() {
  if (!active_) {
    if (firstBoot_) {
      z80_.reset();
      firstBoot_ = false;
    }
    active_ = true;
  } else {
    active_ = false;
  }
}

void Z80Card::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("Z80K"));
  out.boolean(active_);
  out.boolean(firstBoot_);
  z80_.saveState(out);
}

void Z80Card::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("Z80K"));
  active_ = in.boolean();
  firstBoot_ = in.boolean();
  z80_.loadState(in);
}

hw::MasterTime Z80Card::runZ80(hw::MasterTime budgetTicks) {
  const auto budget = static_cast<std::uint32_t>(budgetTicks / ticksPerTState_);
  const std::uint32_t used = z80_.run(budget);
  return static_cast<hw::MasterTime>(used) * ticksPerTState_;
}

std::uint16_t Z80Card::translate(std::uint16_t address) const {
  if (address <= 0xAFFF) return static_cast<std::uint16_t>(address + 0x1000);
  if (address <= 0xBFFF) return static_cast<std::uint16_t>((address & 0x0FFFU) + 0xD000);
  if (address <= 0xCFFF) return static_cast<std::uint16_t>((address & 0x0FFFU) + 0xE000);
  if (address <= 0xDFFF) return static_cast<std::uint16_t>((address & 0x0FFFU) + 0xF000);
  if (address <= 0xEFFF) return static_cast<std::uint16_t>((address & 0x0FFFU) + 0xC000);
  return static_cast<std::uint16_t>(address & 0x0FFFU);
}

std::uint8_t Z80Card::read(std::uint16_t address, unsigned tstates) {
  clock_.advance(static_cast<hw::MasterTime>(tstates) * ticksPerTState_);
  return bus_.read(translate(address));
}

void Z80Card::write(std::uint16_t address, std::uint8_t value, unsigned tstates) {
  clock_.advance(static_cast<hw::MasterTime>(tstates) * ticksPerTState_);
  const std::uint16_t mapped = translate(address);
  if (isOwnSlot(mapped)) {
    // Z80 写本槽 $CnXX：交回 6502，写入本身被卡吸收。
    toggle();
    return;
  }
  bus_.write(mapped, value);
}

void Z80Card::idle(unsigned tstates) {
  clock_.advance(static_cast<hw::MasterTime>(tstates) * ticksPerTState_);
}

}  // namespace ember::bootstrap