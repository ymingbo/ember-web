/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-subor-test.cpp
 * 说明：小霸王式半边矩阵键盘的测试：扫描控制、
 *       矩阵的位置与半边、两张键位表、几种接线方式、复位与全部松开。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-17
 * 备注：扫描位置与半边只经读出的键观察；固件的流程是每个位置先写 $04 读前半边、再写 $06 读后半边，
 *       再写 $04 进入下一个位置的前半边。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "logic/hardware/keyboard-subor/keyboard-subor.hpp"

namespace {

using ember::logic::hardware::KeyboardSubor;
using KeyTable = KeyboardSubor::KeyTable;
using Layout = KeyboardSubor::Layout;

constexpr std::uint8_t RELEASED = 0x1E;

/** 前进到某个位置的前半边。 */
void goToFront(KeyboardSubor& keyboard, unsigned position) {
  keyboard.write(0x05);
  for (unsigned step = 1; step <= position; ++step) {
    keyboard.write(0x04);
    if (step < position) keyboard.write(0x06);
  }
}

/** 读某个位置某个半边的 4 个键（位 1-4，按下为 0）。 */
std::uint8_t readAt(KeyboardSubor& keyboard, unsigned position, bool front) {
  goToFront(keyboard, position);
  if (!front) keyboard.write(0x06);
  return keyboard.read();
}

/** 读到的 4 个键里按下的键序号集合：位 n 对应第 n 个键。 */
unsigned downKeys(std::uint8_t value) { return (~value >> 1) & 0x0FU; }

TEST(KeyboardSubor, NoKeyReadsAllOnesInTheDataBits) {
  KeyboardSubor keyboard;
  EXPECT_EQ(keyboard.read(), RELEASED) << "位置 0 没有键";
  for (unsigned position = 1; position <= 13; ++position) {
    if (position == 10) continue;
    EXPECT_EQ(readAt(keyboard, position, true), RELEASED) << position;
    EXPECT_EQ(readAt(keyboard, position, false), RELEASED) << position;
  }
}

TEST(KeyboardSubor, FourMoveToTheNextPositionAndSixFlipsTheHalf) {
  KeyboardSubor keyboard;
  keyboard.setKey("Digit4", true); /* 位置 1 前半边第 1 个键 */
  keyboard.setKey("F2", true);     /* 位置 1 后半边第 1 个键 */
  keyboard.setKey("KeyD", true);   /* 位置 2 前半边第 2 个键 */
  keyboard.write(0x05);
  keyboard.write(0x04);
  EXPECT_EQ(downKeys(keyboard.read()), 0b0001U) << "$04 进入位置 1 的前半边";
  keyboard.write(0x06);
  EXPECT_EQ(downKeys(keyboard.read()), 0b0001U) << "$06 翻到后半边";
  keyboard.write(0x01);
  keyboard.write(0x03);
  EXPECT_EQ(downKeys(keyboard.read()), 0b0001U) << "位 2 为 0 的写入不是扫描控制";
  keyboard.write(0x04);
  EXPECT_EQ(downKeys(keyboard.read()), 0b0010U) << "位置 2 的前半边";
}

TEST(KeyboardSubor, ThePositionWrapsToPositionOneAfterThirteen) {
  KeyboardSubor keyboard;
  keyboard.setKey("Backquote", true); /* 位置 13 前半边第 1 个键 */
  keyboard.setKey("Digit4", true);    /* 位置 1 前半边第 1 个键 */
  EXPECT_EQ(downKeys(readAt(keyboard, 13, true)), 0b0001U);
  keyboard.write(0x06);
  keyboard.write(0x04);
  EXPECT_EQ(downKeys(keyboard.read()), 0b0001U) << "位置 13 的后半边之后，$04 回到位置 1 的前半边";
}

TEST(KeyboardSubor, WritingSixBeforeFourStillStepsOnTheFallingEdgeOfBitOne) {
  KeyboardSubor keyboard;
  keyboard.setKey("Space", true); /* 位置 9 前半边第 4 个键 */
  keyboard.write(0x05);
  for (int step = 0; step < 8; ++step) {
    keyboard.write(0x06);
    keyboard.write(0x04);
  }
  EXPECT_EQ(downKeys(keyboard.read()), 0b1000U) << "先 $06 再 $04，每一对让位置加 1，回到前半边";
  keyboard.write(0x06);
  keyboard.write(0x04);
  EXPECT_EQ(downKeys(keyboard.read()), 0b0000U) << "再一对到位置 10 的前半边";
}

TEST(KeyboardSubor, APressedKeyClearsItsBitInThePositionAndHalfItSitsIn) {
  KeyboardSubor keyboard;
  EXPECT_TRUE(keyboard.setKey("Digit4", true));
  EXPECT_EQ(readAt(keyboard, 1, true), 0x1C);
  EXPECT_EQ(readAt(keyboard, 1, false), RELEASED);
  EXPECT_TRUE(keyboard.setKey("KeyC", true));
  EXPECT_EQ(readAt(keyboard, 1, true), 0x0C);
  keyboard.setKey("Digit4", false);
  EXPECT_EQ(readAt(keyboard, 1, true), 0x0E);
  EXPECT_TRUE(keyboard.setKey("F2", true));
  EXPECT_EQ(readAt(keyboard, 1, false), 0x1C);
  keyboard.releaseAll();
  EXPECT_EQ(readAt(keyboard, 1, true), RELEASED);
  EXPECT_EQ(readAt(keyboard, 1, false), RELEASED);
}

TEST(KeyboardSubor, PositionTenHasOnlyTheExtendedKeyboardFlagInTheSecondHalf) {
  KeyboardSubor keyboard;
  EXPECT_EQ(readAt(keyboard, 10, true), RELEASED);
  EXPECT_EQ(readAt(keyboard, 10, false), 0x1C);
}

TEST(KeyboardSubor, TheSuborTableWiresTabAltPauseAndControlWhereTheMachineReadsThem) {
  KeyboardSubor keyboard;
  keyboard.setKey("Tab", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 6, true)), 0b1000U);
  keyboard.setKey("AltLeft", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 11, true)), 0b0001U);
  keyboard.setKey("Pause", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 13, true)), 0b0100U);
  keyboard.setKey("ControlLeft", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 6, false)), 0b1000U);
  EXPECT_FALSE(keyboard.setKey("ControlRight", true)) << "右边的 Ctrl 没有接";
  EXPECT_FALSE(keyboard.setKey("AltRight", true)) << "右边的 Alt 没有接";
}

TEST(KeyboardSubor, TheSpaceBarIsWiredToPositionNineAndPositionThirteen) {
  KeyboardSubor keyboard;
  keyboard.setKey("Space", true);
  EXPECT_EQ(readAt(keyboard, 9, true), 0x0E);
  EXPECT_EQ(readAt(keyboard, 13, true), 0x0E);
  EXPECT_EQ(readAt(keyboard, 9, false), RELEASED);
}

TEST(KeyboardSubor, BothShiftKeysAreTheSameKey) {
  KeyboardSubor keyboard;
  EXPECT_TRUE(keyboard.setKey("ShiftLeft", true));
  EXPECT_EQ(readAt(keyboard, 8, false), 0x0E);
  keyboard.setKey("ShiftLeft", false);
  EXPECT_TRUE(keyboard.setKey("ShiftRight", true));
  EXPECT_EQ(readAt(keyboard, 8, false), 0x0E);
}

TEST(KeyboardSubor, UnknownKeysAreRejected) {
  KeyboardSubor keyboard;
  EXPECT_FALSE(keyboard.setKey("F13", true));
  EXPECT_FALSE(keyboard.setKey("", true));
}

TEST(KeyboardSubor, ResetKeepsTheKeysButMovesTheScanBackToTheStart) {
  KeyboardSubor keyboard;
  keyboard.setKey("KeyA", true);
  goToFront(keyboard, 6);
  keyboard.write(0x06);
  EXPECT_EQ(keyboard.read(), 0x1A);
  keyboard.reset();
  EXPECT_EQ(keyboard.read(), RELEASED) << "回到位置 0";
  EXPECT_EQ(readAt(keyboard, 6, false), 0x1A) << "按键保持";
}

TEST(KeyboardSubor, TheReducedLayoutWrapsAfterPositionNine) {
  KeyboardSubor keyboard;
  keyboard.setLayout(Layout::Reduced);
  keyboard.setKey("KeyT", true); /* 位置 9 前半边第 1 个键 */
  keyboard.write(0x05);
  for (int step = 0; step < 9; ++step) keyboard.write(0x04);
  EXPECT_EQ(downKeys(keyboard.read()), 0b0001U);
  keyboard.write(0x04);
  EXPECT_EQ(keyboard.read(), RELEASED) << "过了位置 9 回到位置 0";
}

TEST(KeyboardSubor, TheReducedLayoutCanAlsoWireAltToTheEndKey) {
  KeyboardSubor keyboard;
  keyboard.setLayout(Layout::Reduced, true);
  keyboard.setKey("AltLeft", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 2, true)), 0b1000U) << "End 那一位为按下";
  keyboard.setLayout(Layout::Reduced, false);
  EXPECT_EQ(readAt(keyboard, 2, true), RELEASED);
}

TEST(KeyboardSubor, TheExtendedLayoutSwapsAltAndPauseAndDropsTheSecondSpace) {
  KeyboardSubor keyboard;
  keyboard.setLayout(Layout::Extended);
  keyboard.setKey("AltLeft", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 13, true)), 0b0100U) << "Alt 在 Pause 的位置";
  EXPECT_EQ(readAt(keyboard, 11, true), RELEASED);
  keyboard.releaseAll();
  keyboard.setKey("Pause", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 11, true)), 0b0001U) << "Pause 在 Alt 的位置";
  keyboard.releaseAll();
  keyboard.setKey("Space", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 9, true)), 0b1000U);
  EXPECT_EQ(readAt(keyboard, 13, true), RELEASED) << "位置 13 的第二个空格没有接";
  EXPECT_EQ(readAt(keyboard, 10, false), 0x1C) << "有扩展键盘标志";
}

TEST(KeyboardSubor, TheAltAtPauseLayoutSwapsAltAndPauseWithoutTheExtendedFlag) {
  KeyboardSubor keyboard;
  keyboard.setLayout(Layout::FullAltAtPause);
  keyboard.setKey("AltLeft", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 13, true)), 0b0100U);
  keyboard.releaseAll();
  keyboard.setKey("Space", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 13, true)), 0b1000U) << "第二个空格仍然接着";
  EXPECT_EQ(readAt(keyboard, 10, false), RELEASED) << "没有扩展键盘标志";
}

TEST(KeyboardSubor, TheBbgTableHasItsOwnWiring) {
  KeyboardSubor keyboard(KeyTable::Bbg);
  keyboard.setKey("Pause", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 6, true)), 0b1000U) << "Pause 在位置 6 前半边第 4 个键";
  keyboard.releaseAll();
  keyboard.setKey("AltRight", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 13, true)), 0b0100U) << "左右 Alt 都接在位置 13";
  keyboard.releaseAll();
  keyboard.setKey("NumpadEnter", true);
  EXPECT_EQ(downKeys(readAt(keyboard, 5, true)), 0b0010U) << "小键盘的 Enter 与 Enter 是同一个键";
  keyboard.releaseAll();
  keyboard.setKey("Space", true);
  EXPECT_EQ(readAt(keyboard, 13, true), RELEASED) << "空格只接在位置 9";
}

TEST(KeyboardSubor, BbgModifiersStayDownUntilBothSidesAreReleased) {
  KeyboardSubor keyboard(KeyTable::Bbg);
  keyboard.setKey("ShiftLeft", true);
  keyboard.setKey("ShiftRight", true);
  keyboard.setKey("ShiftLeft", false);
  EXPECT_EQ(downKeys(readAt(keyboard, 8, false)), 0b1000U) << "右 Shift 还按着";
  keyboard.setKey("ShiftRight", false);
  EXPECT_EQ(readAt(keyboard, 8, false), RELEASED);
}

}  /* namespace */
