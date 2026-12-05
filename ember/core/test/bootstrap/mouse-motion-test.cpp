/*
 * ------------------------------------------------------------------------
 * 名称：mouse-motion-test.cpp
 * 说明：鼠标事件到整数位移的换算的测试：带小数的事件流累积成整数位移、滚轮不产生一步、
 *       离开画面时清掉小数并松开按键、按键位的换算。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <optional>

#include "bootstrap/hardware/mouse-motion.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::hardware::MouseMotion;
using ember::bootstrap::hardware::MouseStep;

hw::MouseInput move(double dx, double dy, std::uint8_t buttons = 0) {
  hw::MouseInput input;
  input.kind = hw::MouseKind::Move;
  input.dx = dx;
  input.dy = dy;
  input.buttons = buttons;
  return input;
}

TEST(MouseMotion, SmallFractionalMovesAddUpInsteadOfBeingLost) {
  MouseMotion motion;
  int total = 0;
  for (int index = 0; index < 10; ++index) total += motion.take(move(0.3, 0)).value().dx;
  EXPECT_EQ(total, 3) << "10 次 0.3 合计 3";
}

TEST(MouseMotion, AMoveOfHalfAPixelIsNotEnlarged) {
  MouseMotion motion;
  EXPECT_EQ(motion.take(move(0.6, -0.6)).value().dx, 0);
  const MouseStep step = motion.take(move(0.6, -0.6)).value();
  EXPECT_EQ(step.dx, 1);
  EXPECT_EQ(step.dy, -1);
}

TEST(MouseMotion, TheWheelIsNotAStep) {
  MouseMotion motion;
  hw::MouseInput wheel;
  wheel.kind = hw::MouseKind::Wheel;
  wheel.wheel = 1;
  EXPECT_FALSE(motion.take(wheel).has_value());
}

TEST(MouseMotion, LeavingTheScreenReleasesTheButtonsAndDropsTheFraction) {
  MouseMotion motion;
  static_cast<void>(motion.take(move(0.9, 0, 0x01)));
  hw::MouseInput leave;
  leave.kind = hw::MouseKind::Leave;
  const MouseStep released = motion.take(leave).value();
  EXPECT_FALSE(released.left);
  EXPECT_EQ(released.dx, 0);
  EXPECT_EQ(motion.take(move(0.5, 0)).value().dx, 0) << "离开前留下的 0.9 已经清掉";
}

TEST(MouseMotion, TheHostButtonBitsBecomeLeftRightAndMiddle) {
  MouseMotion motion;
  const MouseStep step = motion.take(move(0, 0, 0x01 | 0x04)).value();
  EXPECT_TRUE(step.left);
  EXPECT_FALSE(step.right);
  EXPECT_TRUE(step.middle);
}

}  /* namespace */
