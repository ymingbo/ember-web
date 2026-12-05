/*
 * ------------------------------------------------------------------------
 * 名称：nametable-quarter.cpp
 * 说明：按名称表分四带读图案的显示电路的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mapper-chips/nametable-quarter/nametable-quarter.hpp"

namespace ember::logic::hardware::mapper_chips {

namespace {

/** 图案地址的位 12（选图案表）、其余 12 位（4K 单元内的偏移），后半区在图案 RAM 里从 16K 起。 */
constexpr std::uint16_t TABLE_BIT = 0x1000;
constexpr std::uint16_t UNIT_MASK = 0x0FFF;
constexpr std::size_t UNIT_SIZE = 0x1000;
constexpr std::size_t HALF_SIZE = 0x4000;

}  /* namespace */

void NametableQuarter::reset() {
  bitmapMode_ = false;
  fetch_.reset();
}

void NametableQuarter::writeRegister(std::uint16_t address, std::uint8_t value) {
  static_cast<void>(address);
  bitmapMode_ = value != 0;
}

/** 位图模式下背景的图案读取：位 12 选半区，带号选半区里的 4K 单元。 */
std::optional<std::uint8_t> NametableQuarter::readVideo(std::uint16_t address, const contracts::hardware::VideoSource& source) const {
  if (!bitmapMode_ || !fetch_.background() || address >= shared::video::PATTERN_TABLE_END) return std::nullopt;
  const std::size_t half = (address & TABLE_BIT) != 0 ? HALF_SIZE : 0;
  const std::size_t band = shared::video::nametableBand(fetch_.tileAddress());
  return source.characterRam(half + band * UNIT_SIZE + (address & UNIT_MASK));
}

std::size_t NametableQuarter::bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const {
  static_cast<void>(space);
  static_cast<void>(address);
  return 0;
}

unsigned NametableQuarter::bank(contracts::hardware::BankSpace space, std::uint16_t address) const {
  static_cast<void>(space);
  static_cast<void>(address);
  return 0;
}

std::vector<contracts::hardware::CircuitStateField> NametableQuarter::state() const { return {{"bitmap", bitmapMode_ ? 1U : 0U, "位图模式是否打开"}, {"band", shared::video::nametableBand(fetch_.tileAddress()), "当前带号（0 到 3）"}}; }

}  /* namespace ember::logic::hardware::mapper_chips */
