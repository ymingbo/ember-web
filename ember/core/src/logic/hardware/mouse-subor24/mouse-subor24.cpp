/*
 * ------------------------------------------------------------------------
 * 名称：mouse-subor24.cpp
 * 说明：小霸王学习卡的 24 位串口鼠标的实现，见 mouse-subor24.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mouse-subor24/mouse-subor24.hpp"

#include <cstdlib>

namespace ember::logic::hardware {

namespace {

/** 包里各部分的位置。 */
constexpr std::uint32_t BIT_RIGHT = 0x010000;
constexpr std::uint32_t BIT_LEFT = 0x020000;
constexpr std::uint32_t BIT_DOWN = 0x040000;
constexpr std::uint32_t BIT_UP = 0x080000;
constexpr std::uint32_t BIT_FAST = 0x200000;
constexpr unsigned X_SHIFT = 8;
constexpr unsigned BUTTON_SHIFT = 22;
/** 包里两个按键的位（移到 BUTTON_SHIFT 之前）。 */
constexpr std::uint32_t PACKET_LEFT = 0x02;
constexpr std::uint32_t PACKET_RIGHT = 0x01;
constexpr std::uint32_t COUNT_BITS = 0xFFFF;
/** 一个包里一个方向最多放的位移。 */
constexpr int MAX_COUNT = 127;
/** 位移大于它时包里置“快速移动”位。 */
constexpr int SLOW_COUNT = 1;
/** 写 $4016 的低三位等于它时装包。 */
constexpr std::uint8_t LOAD_MASK = 0x07;
constexpr std::uint8_t LOAD_VALUE = 0x01;

/** 界面的位移减半（保留最低位），使一像素的移动仍然算一次移动。 */
int halve(int value) { return (value >> 1) | (value & 1); }

}  /* namespace */

/** 回到刚上电的样子：没有包、没有累积、没有按键。 */
void MouseSubor24::reset() {
  packet_ = 0;
  bitPosition_ = PACKET_BITS;
  motion_.clear();
  buttons_ = 0;
}

/** 位移累积到下一个包才送出，按键取最近一次的状态。 */
void MouseSubor24::move(int dx, int dy, std::uint8_t buttons) {
  motion_.add(halve(dx), halve(dy));
  buttons_ = buttons;
}

/** 低三位为 1 时把累积的位移取一部分放进包里，放进去的部分从累积里扣掉。 */
void MouseSubor24::write(std::uint8_t value) {
  if ((value & LOAD_MASK) != LOAD_VALUE) return;
  const shared::Motion taken = motion_.take(-MAX_COUNT, MAX_COUNT);
  const int amountX = std::abs(taken.dx);
  const int amountY = std::abs(taken.dy);
  std::uint32_t packet = 0;
  if (taken.dy < 0) packet |= BIT_UP | static_cast<std::uint32_t>(amountY);
  else if (taken.dy > 0) packet |= BIT_DOWN | static_cast<std::uint32_t>(amountY);
  if (taken.dx < 0) packet |= BIT_LEFT | (static_cast<std::uint32_t>(amountX) << X_SHIFT);
  else if (taken.dx > 0) packet |= BIT_RIGHT | (static_cast<std::uint32_t>(amountX) << X_SHIFT);
  if (amountX > SLOW_COUNT || amountY > SLOW_COUNT) packet |= BIT_FAST;
  const std::uint32_t buttons = ((buttons_ & BUTTON_LEFT) != 0 ? PACKET_LEFT : 0U) | ((buttons_ & BUTTON_RIGHT) != 0 ? PACKET_RIGHT : 0U);
  packet |= buttons << BUTTON_SHIFT;
  if (invertCounts_) packet ^= COUNT_BITS;
  packet_ = packet;
  bitPosition_ = 0;
}

/** 高位在先，读完 24 位之后不再有位。 */
bool MouseSubor24::read() {
  if (bitPosition_ >= PACKET_BITS) return false;
  const bool bit = ((packet_ >> (PACKET_BITS - 1 - bitPosition_)) & 1U) != 0;
  ++bitPosition_;
  return bit;
}

}  /* namespace ember::logic::hardware */
