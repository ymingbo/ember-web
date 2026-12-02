/*
 * ------------------------------------------------------------------------
 * 名称：mouse-bung.cpp
 * 说明：邦谷鼠标的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mouse-bung/mouse-bung.hpp"

#include <algorithm>

namespace ember::logic::hardware {

void MouseBung::reset() {
  accumulatedX_ = 0;
  accumulatedY_ = 0;
  buttons_ = 0;
}

void MouseBung::move(int dx, int dy, std::uint8_t buttons) {
  accumulatedX_ += dx;
  accumulatedY_ += dy;
  buttons_ = buttons;
}

MouseBung::Report MouseBung::take() {
  const int dx = std::clamp(accumulatedX_, -128, 127);
  const int dy = std::clamp(accumulatedY_, -128, 127);
  accumulatedX_ -= dx;
  accumulatedY_ -= dy;
  return Report{static_cast<std::int8_t>(dx), static_cast<std::int8_t>(dy), buttons_};
}

}  // namespace ember::logic::hardware
