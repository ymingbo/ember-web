/*
 * ------------------------------------------------------------------------
 * 名称：mouse-motion.cpp
 * 说明：鼠标事件到整数位移的换算，见 mouse-motion.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/mouse-motion.hpp"

#include <cmath>

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

/** 界面的按键位。 */
constexpr std::uint8_t HOST_LEFT = 0x01;
constexpr std::uint8_t HOST_RIGHT = 0x02;
constexpr std::uint8_t HOST_MIDDLE = 0x04;
/** 取整前补的微小量：10 次 0.3 累加出 2.9999999999999996，不补会少走一步。 */
constexpr double WHOLE_EPSILON = 1e-9;

/** 朝 0 取整，累加的浮点误差不让差一点点的整数少一步。 */
double wholePart(double value) { return std::trunc(value + std::copysign(WHOLE_EPSILON, value)); }

}  /* namespace */

/** 离开画面时松开全部按键；其余事件把位移加进留下的小数，取出整数部分。 */
std::optional<MouseStep> MouseMotion::take(const hw::MouseInput& input) {
  if (input.kind == hw::MouseKind::Wheel) return std::nullopt;
  if (input.kind == hw::MouseKind::Leave) {
    reset();
    return MouseStep{};
  }
  remainderX_ += input.dx;
  remainderY_ += input.dy;
  const double wholeX = wholePart(remainderX_);
  const double wholeY = wholePart(remainderY_);
  remainderX_ -= wholeX;
  remainderY_ -= wholeY;
  return MouseStep{static_cast<int>(wholeX), static_cast<int>(wholeY), (input.buttons & HOST_LEFT) != 0,
                   (input.buttons & HOST_RIGHT) != 0, (input.buttons & HOST_MIDDLE) != 0};
}

void MouseMotion::reset() {
  remainderX_ = 0;
  remainderY_ = 0;
}

}  /* namespace ember::bootstrap::hardware */
