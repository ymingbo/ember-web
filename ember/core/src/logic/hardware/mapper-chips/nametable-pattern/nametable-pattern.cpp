/*
 * ------------------------------------------------------------------------
 * 名称：nametable-pattern.cpp
 * 说明：“背景图案表跟随名称表”电路的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mapper-chips/nametable-pattern/nametable-pattern.hpp"

namespace ember::logic::hardware::mapper_chips {

namespace {

/** 名称表地址里选名称表的位 11-10。 */
constexpr unsigned NAMETABLE_SHIFT = 10;
constexpr unsigned NAMETABLE_MASK = 0x03;
/** 写入值里四个名称表的开关（位 0 到 3）。 */
constexpr std::uint8_t NAMETABLE_SWITCHES = 0x0F;
/** 图案地址的位 12：选图案表 1。 */
constexpr std::uint16_t TABLE_BIT = 0x1000;

}  /* namespace */

void NametablePattern::reset() {
  mask_ = 0;
  fetch_.reset();
}

void NametablePattern::writeRegister(std::uint16_t address, std::uint8_t value) {
  static_cast<void>(address);
  mask_ = static_cast<std::uint8_t>(value & NAMETABLE_SWITCHES);
}

/** 背景的图案读取按图块所在名称表的开关选图案表 1。 */
std::uint16_t NametablePattern::remapVideoRead(std::uint16_t address) const {
  if (!fetch_.background() || address >= shared::video::PATTERN_TABLE_END) return address;
  const unsigned nametable = (fetch_.tileAddress() >> NAMETABLE_SHIFT) & NAMETABLE_MASK;
  return ((mask_ >> nametable) & 1U) != 0 ? static_cast<std::uint16_t>(address | TABLE_BIT) : address;
}

std::size_t NametablePattern::bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const {
  static_cast<void>(space);
  static_cast<void>(address);
  return 0;
}

unsigned NametablePattern::bank(contracts::hardware::BankSpace space, std::uint16_t address) const {
  static_cast<void>(space);
  static_cast<void>(address);
  return 0;
}

std::vector<contracts::hardware::CircuitStateField> NametablePattern::state() const { return {{"mask", mask_, "各名称表的“读图案表 1”开关，位 n 对应名称表 n"}}; }

}  /* namespace ember::logic::hardware::mapper_chips */
