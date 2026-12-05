/*
 * ------------------------------------------------------------------------
 * 名称：mouse-bung-test.cpp
 * 说明：邦谷鼠标的测试：位移累积、一次最多取走 -128 到 127、
 *       超出的留到下次、按键取现在的状态、复位清空。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include "logic/hardware/mouse-bung/mouse-bung.hpp"

namespace {

using ember::logic::hardware::MouseBung;

TEST(MouseBung, MovementsAccumulateUntilTheyAreTaken) {
  MouseBung mouse;
  mouse.move(3, -2, 0);
  mouse.move(4, -5, 0);
  const MouseBung::Report report = mouse.take();
  EXPECT_EQ(report.dx, 7);
  EXPECT_EQ(report.dy, -7);
  const MouseBung::Report empty = mouse.take();
  EXPECT_EQ(empty.dx, 0);
  EXPECT_EQ(empty.dy, 0);
}

TEST(MouseBung, AReportIsClampedAndTheRestWaitsForTheNextOne) {
  MouseBung mouse;
  mouse.move(300, -300, 0);
  const MouseBung::Report first = mouse.take();
  EXPECT_EQ(first.dx, 127);
  EXPECT_EQ(first.dy, -128);
  const MouseBung::Report second = mouse.take();
  EXPECT_EQ(second.dx, 127);
  EXPECT_EQ(second.dy, -128);
  const MouseBung::Report third = mouse.take();
  EXPECT_EQ(third.dx, 46);
  EXPECT_EQ(third.dy, -44);
}

TEST(MouseBung, ButtonsFollowTheLatestEventAndSurviveTakingTheMovement) {
  MouseBung mouse;
  mouse.move(0, 0, MouseBung::BUTTON_LEFT | MouseBung::BUTTON_MIDDLE);
  EXPECT_EQ(mouse.take().buttons, MouseBung::BUTTON_LEFT | MouseBung::BUTTON_MIDDLE);
  EXPECT_EQ(mouse.take().buttons, MouseBung::BUTTON_LEFT | MouseBung::BUTTON_MIDDLE) << "按键是状态，不随取走清零";
  mouse.move(0, 0, 0);
  EXPECT_EQ(mouse.take().buttons, 0);
}

TEST(MouseBung, ResetClearsMovementAndButtons) {
  MouseBung mouse;
  mouse.move(10, 10, MouseBung::BUTTON_RIGHT);
  mouse.reset();
  const MouseBung::Report report = mouse.take();
  EXPECT_EQ(report.dx, 0);
  EXPECT_EQ(report.dy, 0);
  EXPECT_EQ(report.buttons, 0);
}

TEST(MouseBung, AReportIsEncodedAsTheThreeBytesTheSystemReads) {
  const auto bytes = MouseBung::encode(MouseBung::Report{-128, 127, MouseBung::BUTTON_RIGHT});
  EXPECT_EQ(bytes[0], 0xC0 | 0x10 | 0x04 | 0x02) << "右键在位 4，纵向高两位在位 2-3，横向高两位在位 0-1";
  EXPECT_EQ(bytes[1], 0x80) << "横向位移的低 6 位";
  EXPECT_EQ(bytes[2], 0x80 | 0x3F) << "纵向位移的低 6 位";
}

}  /* namespace */
