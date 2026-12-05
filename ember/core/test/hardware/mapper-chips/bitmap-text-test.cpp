/*
 * ------------------------------------------------------------------------
 * 名称：bitmap-text-test.cpp
 * 说明：位图文字显示电路的测试：关闭时不改写；
 *       打开后背景的两次图案读取按名称表地址改写（位 9 选图案表、
 *       位 0 选每格的前后 8 字节），精灵的读取与图案表之外的地址不改写。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：背景图块的取指顺序是名称表字节、属性字节、两次图案读取。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "logic/hardware/mapper-chips/bitmap-text/bitmap-text.hpp"

namespace {

using ember::logic::hardware::mapper_chips::BitmapText;

/** 一个背景图块的取指：名称表字节、属性字节。 */
void fetchTile(BitmapText& chip, std::uint16_t nametableAddress) {
  chip.onVideoAddress(nametableAddress);
  chip.onVideoAddress(0x23C0);
}

TEST(BitmapText, ClosedCircuitDoesNotRewriteAddresses) {
  BitmapText chip;
  chip.reset();
  fetchTile(chip, 0x2201);
  chip.onVideoAddress(0x0150);
  EXPECT_EQ(chip.remapVideoRead(0x0150), 0x0150U);
}

TEST(BitmapText, LowerHalfAndOddColumnPickTheSecondTableAndTheSecondEightBytes) {
  BitmapText chip;
  chip.reset();
  chip.writeRegister(0, 1);
  fetchTile(chip, 0x2201);
  chip.onVideoAddress(0x0150);
  EXPECT_EQ(chip.remapVideoRead(0x0150), 0x1158U);
}

TEST(BitmapText, UpperHalfAndEvenColumnUseTheFirstTableAndTheFirstEightBytes) {
  BitmapText chip;
  chip.reset();
  chip.writeRegister(0, 1);
  fetchTile(chip, 0x2004);
  chip.onVideoAddress(0x1158);
  EXPECT_EQ(chip.remapVideoRead(0x1158), 0x0150U);
}

TEST(BitmapText, SpritesAndAddressesOutsideThePatternTableAreLeftAlone) {
  BitmapText chip;
  chip.reset();
  chip.writeRegister(0, 1);
  chip.onVideoAddress(0x2201);
  chip.onVideoAddress(0x0150);
  EXPECT_EQ(chip.remapVideoRead(0x0150), 0x0150U);
  EXPECT_EQ(chip.remapVideoRead(0x2400), 0x2400U);
}

TEST(BitmapText, BothPlanesOfABackgroundTileReadTheSameByte) {
  BitmapText chip;
  chip.reset();
  chip.writeRegister(0, 1);
  fetchTile(chip, 0x2021);
  chip.onVideoAddress(0x0123);
  EXPECT_EQ(chip.remapVideoRead(0x0123), 0x012BU);
  chip.onVideoAddress(0x012B);
  EXPECT_EQ(chip.remapVideoRead(0x012B), 0x012BU) << "高位平面与低位平面读同一个字节";
}

TEST(BitmapText, TheMachineSwitchTurnsTheModeOnAndPowerOnTurnsItOff) {
  BitmapText chip;
  chip.reset();
  chip.setBitmapMode(true);
  EXPECT_TRUE(chip.bitmapMode());
  fetchTile(chip, 0x2201);
  chip.onVideoAddress(0x0150);
  EXPECT_EQ(chip.remapVideoRead(0x0150), 0x1158U) << "整机主板的开关与写寄存器效果相同";
  chip.reset();
  EXPECT_FALSE(chip.bitmapMode());
}

}  /* namespace */
