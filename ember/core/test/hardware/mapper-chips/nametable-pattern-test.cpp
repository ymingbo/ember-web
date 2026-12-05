/*
 * ------------------------------------------------------------------------
 * 名称：nametable-pattern-test.cpp
 * 说明：名称表图案选择电路的测试：开关位 n 为 1 时，
 *       落在名称表 n 的背景图块读图案表 1；精灵与开关为 0 的名称表不改写。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：背景图块的取指顺序是名称表字节、属性字节、两次图案读取；只有低 4 位开关有效。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "logic/hardware/mapper-chips/nametable-pattern/nametable-pattern.hpp"

namespace {

using ember::logic::hardware::mapper_chips::NametablePattern;

/** 一个背景图块的取指：名称表字节、属性字节。 */
void fetchTile(NametablePattern& chip, std::uint16_t nametableAddress) {
  chip.onVideoAddress(nametableAddress);
  chip.onVideoAddress(static_cast<std::uint16_t>((nametableAddress & 0x2C00) | 0x3C0));
}

TEST(NametablePattern, BackgroundOfASwitchedNametableReadsPatternTableOne) {
  NametablePattern chip;
  chip.reset();
  chip.writeRegister(0, 0x04);
  fetchTile(chip, 0x2805);
  chip.onVideoAddress(0x0020);
  EXPECT_EQ(chip.remapVideoRead(0x0020), 0x1020U);
}

TEST(NametablePattern, NametablesWhoseSwitchIsOffAreNotRewritten) {
  NametablePattern chip;
  chip.reset();
  chip.writeRegister(0, 0x04);
  fetchTile(chip, 0x2005);
  chip.onVideoAddress(0x0020);
  EXPECT_EQ(chip.remapVideoRead(0x0020), 0x0020U);
}

TEST(NametablePattern, SpritesAreNotRewrittenEvenOnASwitchedNametable) {
  NametablePattern chip;
  chip.reset();
  chip.writeRegister(0, 0x0F);
  chip.onVideoAddress(0x2005);
  chip.onVideoAddress(0x0020);
  EXPECT_EQ(chip.remapVideoRead(0x0020), 0x0020U);
}

TEST(NametablePattern, OnlyTheLowFourSwitchBitsCount) {
  NametablePattern chip;
  chip.reset();
  chip.writeRegister(0, 0xF0);
  fetchTile(chip, 0x2005);
  chip.onVideoAddress(0x0020);
  EXPECT_EQ(chip.remapVideoRead(0x0020), 0x0020U);
}

}  /* namespace */
