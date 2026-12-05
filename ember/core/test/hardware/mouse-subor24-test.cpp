/*
 * ------------------------------------------------------------------------
 * 名称：mouse-subor24-test.cpp
 * 说明：小霸王学习卡 24 位串口鼠标的测试：包的位、
 *       位移累积与分包、方向与快速位、按键、计数反相、读完后无位。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "logic/hardware/mouse-subor24/mouse-subor24.hpp"

namespace {

using ember::logic::hardware::MouseSubor24;

/** 写 $4016 装包，再把 24 位按高位在先读成一个数。 */
std::uint32_t latchAndRead(MouseSubor24& mouse) {
  mouse.write(0x01);
  std::uint32_t packet = 0;
  for (unsigned index = 0; index < MouseSubor24::PACKET_BITS; ++index) packet = (packet << 1) | (mouse.read() ? 1U : 0U);
  return packet;
}

TEST(MouseSubor24, AMovementIsHalvedAndTurnsIntoDirectionBitsAndMagnitudes) {
  MouseSubor24 mouse;
  mouse.move(10, -6, 0);
  const std::uint32_t packet = latchAndRead(mouse);
  EXPECT_EQ(packet & 0x7F, 3U) << "纵向 6 减半为 3";
  EXPECT_EQ((packet >> 8) & 0x7F, 5U) << "横向 10 减半为 5";
  EXPECT_NE(packet & 0x010000, 0U) << "向右";
  EXPECT_NE(packet & 0x080000, 0U) << "向上（纵向为负）";
  EXPECT_EQ(packet & 0x020000, 0U);
  EXPECT_EQ(packet & 0x040000, 0U);
  EXPECT_NE(packet & 0x200000, 0U) << "有一个方向的位移大于 1";
}

TEST(MouseSubor24, AOnePixelMoveIsStillAMove) {
  MouseSubor24 mouse;
  mouse.move(1, 0, 0);
  const std::uint32_t packet = latchAndRead(mouse);
  EXPECT_EQ((packet >> 8) & 0x7F, 1U);
  EXPECT_EQ(packet & 0x200000, 0U) << "位移不大于 1 时没有快速位";
}

TEST(MouseSubor24, WhatDoesNotFitInOnePacketWaitsForTheNextOne) {
  MouseSubor24 mouse;
  mouse.move(400, 0, 0);
  EXPECT_EQ((latchAndRead(mouse) >> 8) & 0x7F, 127U);
  EXPECT_EQ((latchAndRead(mouse) >> 8) & 0x7F, 73U) << "200 减去 127";
  EXPECT_EQ((latchAndRead(mouse) >> 8) & 0x7F, 0U);
}

TEST(MouseSubor24, ButtonsGoIntoTheTopTwoBitsAndFollowTheLatestEvent) {
  MouseSubor24 mouse;
  mouse.move(0, 0, MouseSubor24::BUTTON_LEFT);
  EXPECT_EQ(latchAndRead(mouse) >> 22, 0x02U);
  mouse.move(0, 0, MouseSubor24::BUTTON_RIGHT);
  EXPECT_EQ(latchAndRead(mouse) >> 22, 0x01U);
  mouse.move(0, 0, 0);
  EXPECT_EQ(latchAndRead(mouse) >> 22, 0x00U);
}

TEST(MouseSubor24, InvertedCountsFlipTheLowSixteenBitsOnly) {
  MouseSubor24 mouse(true);
  mouse.move(4, 4, MouseSubor24::BUTTON_LEFT);
  const std::uint32_t packet = latchAndRead(mouse);
  EXPECT_EQ(packet & 0x7F, 0x7FU ^ 2U) << "纵向 2 取反";
  EXPECT_EQ((packet >> 8) & 0xFF, 0xFFU ^ 2U) << "横向 2 取反（含位 7）";
  EXPECT_NE(packet & 0x010000, 0U) << "方向位照旧";
  EXPECT_EQ(packet >> 22, 0x02U) << "按键位照旧";
}

TEST(MouseSubor24, OnlyAWriteWithTheLowThreeBitsEqualToOneLatchesAPacket) {
  MouseSubor24 mouse;
  mouse.move(8, 0, 0);
  mouse.write(0x00);
  mouse.write(0x03);
  mouse.write(0x05);
  EXPECT_FALSE(mouse.shifting());
  EXPECT_FALSE(mouse.read());
  mouse.write(0x09);
  EXPECT_TRUE(mouse.shifting()) << "低三位为 1 的写入装包";
}

TEST(MouseSubor24, ReadsPastThePacketReturnNothing) {
  MouseSubor24 mouse;
  mouse.move(2, 2, MouseSubor24::BUTTON_LEFT | MouseSubor24::BUTTON_RIGHT);
  latchAndRead(mouse);
  EXPECT_FALSE(mouse.shifting());
  for (int index = 0; index < 5; ++index) EXPECT_FALSE(mouse.read());
}

TEST(MouseSubor24, ResetClearsThePacketTheMovementAndTheButtons) {
  MouseSubor24 mouse;
  mouse.move(20, 20, MouseSubor24::BUTTON_LEFT);
  mouse.write(0x01);
  mouse.reset();
  EXPECT_FALSE(mouse.shifting());
  EXPECT_EQ(latchAndRead(mouse), 0U);
}

}  /* namespace */
