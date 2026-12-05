/*
 * ------------------------------------------------------------------------
 * 名称：mouse-bung.cpp
 * 说明：邦谷鼠标的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mouse-bung/mouse-bung.hpp"

namespace ember::logic::hardware {

namespace {

/** 一次取走的位移的范围（一个有符号字节）。 */
constexpr int TAKE_MIN = -128;
constexpr int TAKE_MAX = 127;
/** 报告第 0 个字节的固定高两位，后两个字节的固定最高位。 */
constexpr std::uint8_t FIRST_MARK = 0xC0;
constexpr std::uint8_t MOTION_MARK = 0x80;
/** 位移的低 6 位与高 2 位。 */
constexpr std::uint8_t MOTION_LOW = 0x3F;
constexpr std::uint8_t MOTION_HIGH = 0xC0;

}  /* namespace */

void MouseBung::reset() {
  motion_.clear();
  buttons_ = 0;
}

void MouseBung::move(int dx, int dy, std::uint8_t buttons) {
  motion_.add(dx, dy);
  buttons_ = buttons;
}

MouseBung::Report MouseBung::take() {
  const shared::Motion taken = motion_.take(TAKE_MIN, TAKE_MAX);
  return Report{static_cast<std::int8_t>(taken.dx), static_cast<std::int8_t>(taken.dy), buttons_};
}

bool MouseBung::hasActivity(std::uint8_t lastButtons) const { return motion_.x() != 0 || motion_.y() != 0 || buttons_ != lastButtons; }

/* 第 0 个字节放左右键与两个位移的高两位，后两个字节放位移的低 6 位。 */
std::array<std::uint8_t, MouseBung::REPORT_BYTES> MouseBung::encode(const Report& report) {
  const auto dx = static_cast<std::uint8_t>(report.dx);
  const auto dy = static_cast<std::uint8_t>(report.dy);
  const auto first = static_cast<std::uint8_t>(FIRST_MARK | ((report.buttons & BUTTON_LEFT) << 5) | ((report.buttons & BUTTON_RIGHT) << 3) |
                                               ((dy & MOTION_HIGH) >> 4) | ((dx & MOTION_HIGH) >> 6));
  return {first, static_cast<std::uint8_t>(MOTION_MARK | (dx & MOTION_LOW)), static_cast<std::uint8_t>(MOTION_MARK | (dy & MOTION_LOW))};
}

}  /* namespace ember::logic::hardware */
