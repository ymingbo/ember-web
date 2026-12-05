/*
 * ------------------------------------------------------------------------
 * 名称：bitmap-text.cpp
 * 说明：位图文字显示电路的实现，见 bitmap-text.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mapper-chips/bitmap-text/bitmap-text.hpp"

namespace ember::logic::hardware::mapper_chips {

namespace {

/** 图案地址的位 12（图案表选择）与位 3（图块内低位平面与高位平面的分界）。 */
constexpr std::uint16_t TABLE_BIT = 0x1000;
constexpr std::uint16_t PLANE_BIT = 0x0008;
/** 名称表地址的位 9（第 16 行起为屏幕下半）与位 0（列的奇偶）。 */
constexpr std::uint16_t LOWER_HALF_BIT = 0x0200;
constexpr std::uint16_t ODD_COLUMN_BIT = 0x0001;

}  /* namespace */

void BitmapText::reset() {
  bitmapMode_ = false;
  fetch_.reset();
}

void BitmapText::writeRegister(std::uint16_t address, std::uint8_t value) {
  static_cast<void>(address);
  bitmapMode_ = value != 0;
}

/** 图案表 = 屏幕上下半，平面位 = 列的奇偶，两个位平面读到同一个字节。 */
std::uint16_t BitmapText::remapVideoRead(std::uint16_t address) const {
  if (!bitmapMode_ || !fetch_.background() || address >= shared::video::PATTERN_TABLE_END) return address;
  const std::uint16_t tile = fetch_.tileAddress();
  auto remapped = static_cast<std::uint16_t>(address & ~(TABLE_BIT | PLANE_BIT));
  if ((tile & LOWER_HALF_BIT) != 0) remapped = static_cast<std::uint16_t>(remapped | TABLE_BIT);
  if ((tile & ODD_COLUMN_BIT) != 0) remapped = static_cast<std::uint16_t>(remapped | PLANE_BIT);
  return remapped;
}

std::size_t BitmapText::bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const {
  static_cast<void>(space);
  static_cast<void>(address);
  return 0;
}

unsigned BitmapText::bank(contracts::hardware::BankSpace space, std::uint16_t address) const {
  static_cast<void>(space);
  static_cast<void>(address);
  return 0;
}

std::vector<contracts::hardware::CircuitStateField> BitmapText::state() const {
  return {{"bitmap", bitmapMode_ ? 1U : 0U, "位图模式是否打开"}};
}

}  /* namespace ember::logic::hardware::mapper_chips */
