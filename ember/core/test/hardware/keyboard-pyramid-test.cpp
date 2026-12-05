/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-pyramid-test.cpp
 * 说明：逐列读出的矩阵键盘的测试：三种扫描写法的行列命令、逐列读键与读出的极性、行号回绕、
 *       读不到键的行、键位表、无副作用的读、复位与全部松开。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：行列位置只经读出的键观察。金字塔写法的扫描流程与学习机的程序一致：写 $01、写 $02，
 *       连读 8 次得到当前行的 8 列，写 $07 换到下一行。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <initializer_list>

#include "logic/hardware/keyboard-pyramid/keyboard-pyramid.hpp"

namespace {

using ember::logic::hardware::KeyboardPyramid;
using Protocol = KeyboardPyramid::Protocol;

constexpr std::uint8_t BIT = KeyboardPyramid::DATA_MASK;

/** 按金字塔写法读整个矩阵：scan[行] 的位 n 是列 n 的键（按下为 1）。 */
std::array<std::uint8_t, KeyboardPyramid::ROWS> scan(KeyboardPyramid& keyboard) {
  std::array<std::uint8_t, KeyboardPyramid::ROWS> result{};
  keyboard.write(0x01);
  for (unsigned row = 0; row < KeyboardPyramid::ROWS; ++row) {
    keyboard.write(0x02);
    std::uint8_t bits = 0;
    for (unsigned column = 0; column < KeyboardPyramid::COLUMNS; ++column) {
      if ((keyboard.read() & BIT) != 0) bits = static_cast<std::uint8_t>(bits | (1U << column));
    }
    result[row] = bits;
    keyboard.write(0x07);
  }
  return result;
}

/** 从当前列起读 count 次，返回读出为 1 的次序集合（位 n 对应第 n 次读）。 */
unsigned readOnes(KeyboardPyramid& keyboard, unsigned count = 8) {
  unsigned ones = 0;
  for (unsigned index = 0; index < count; ++index) {
    if (keyboard.read() == BIT) ones |= 1U << index;
  }
  return ones;
}

TEST(KeyboardPyramid, WithNoKeyPressedEveryPositionReadsZero) {
  KeyboardPyramid keyboard;
  for (const std::uint8_t row : scan(keyboard)) EXPECT_EQ(row, 0);
}

TEST(KeyboardPyramid, OnlyBitOneIsDriven) {
  KeyboardPyramid keyboard;
  keyboard.setKey("Space", true);
  keyboard.write(0x01);
  keyboard.write(0x02);
  for (unsigned column = 0; column < 8; ++column) EXPECT_EQ(keyboard.read() & ~BIT, 0);
}

TEST(KeyboardPyramid, APressedKeyShowsUpAtItsRowAndColumn) {
  KeyboardPyramid keyboard;
  /* 第 0 行列 6 是空格，第 2 行列 4 是 A，第 11 行列 7 是上光标。 */
  keyboard.setKey("Space", true);
  keyboard.setKey("KeyA", true);
  keyboard.setKey("ArrowUp", true);
  const auto matrix = scan(keyboard);
  EXPECT_EQ(matrix[0], 1U << 6);
  EXPECT_EQ(matrix[2], 1U << 4);
  EXPECT_EQ(matrix[11], 1U << 7);
  for (unsigned row : {1U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U, 12U}) EXPECT_EQ(matrix[row], 0) << "第 " << row << " 行";
}

TEST(KeyboardPyramid, ReleasingAKeyOrAllKeysRestoresTheMatrix) {
  KeyboardPyramid keyboard;
  keyboard.setKey("KeyQ", true);
  keyboard.setKey("KeyW", true);
  keyboard.setKey("KeyQ", false);
  EXPECT_EQ(scan(keyboard)[3], 1U << 1);
  keyboard.releaseAll();
  for (const std::uint8_t row : scan(keyboard)) EXPECT_EQ(row, 0);
}

TEST(KeyboardPyramid, BeyondColumnSevenReadsZero) {
  KeyboardPyramid keyboard;
  keyboard.setKey("Escape", true); /* 第 0 行列 7 */
  keyboard.write(0x01);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard, 9), 1U << 7) << "第 8 次读到 Esc，第 9 次没有键";
}

TEST(KeyboardPyramid, CommandTwoRewindsTheColumn) {
  KeyboardPyramid keyboard;
  keyboard.setKey("Escape", true); /* 第 0 行列 7 */
  keyboard.write(0x01);
  keyboard.write(0x02);
  readOnes(keyboard, 3);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard), 1U << 7);
}

TEST(KeyboardPyramid, CommandsOneAndZeroGoToRowZeroAndSixAndSevenAdvanceTheRow) {
  KeyboardPyramid keyboard;
  keyboard.setKey("KeyX", true); /* 第 3 行列 0 */
  keyboard.setKey("Tab", true);  /* 第 0 行列 1 */
  keyboard.write(0x06);
  keyboard.write(0x07);
  keyboard.write(0x07);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard), 1U << 0);
  keyboard.write(0x00);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard), 1U << 1);
  keyboard.write(0x07);
  keyboard.write(0x01);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard), 1U << 1);
}

TEST(KeyboardPyramid, OtherCommandWordsDoNothing) {
  KeyboardPyramid keyboard;
  keyboard.setKey("F1", true); /* 第 1 行列 1 */
  keyboard.write(0x06);
  static_cast<void>(keyboard.read());
  for (const std::uint8_t value : std::initializer_list<std::uint8_t>{0x03, 0x04, 0x05, 0x08, 0xFF}) keyboard.write(value);
  EXPECT_EQ(keyboard.read(), BIT) << "仍在第 1 行，下一列是列 1";
}

TEST(KeyboardPyramid, TheRowWrapsAroundAfterTheLastRow) {
  KeyboardPyramid keyboard;
  keyboard.setKey("Pause", true); /* 第 12 行列 7 */
  keyboard.setKey("Escape", true); /* 第 0 行列 7 */
  keyboard.write(0x01);
  for (unsigned step = 0; step < KeyboardPyramid::ROWS - 1; ++step) keyboard.write(0x07);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard), 1U << 7) << "第 12 行";
  keyboard.write(0x07);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard), 1U << 7) << "回到第 0 行";
  keyboard.setKey("Escape", false);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard), 0U);
}

TEST(KeyboardPyramid, TheTwoSidesOfAModifierShareOneKey) {
  KeyboardPyramid keyboard;
  keyboard.setKey("ShiftRight", true);
  EXPECT_EQ(scan(keyboard)[0], 1U << 0);
  keyboard.setKey("ShiftRight", false);
  keyboard.setKey("ShiftLeft", true);
  EXPECT_EQ(scan(keyboard)[0], 1U << 0);
  keyboard.setKey("ShiftLeft", false);
  keyboard.setKey("ControlRight", true);
  EXPECT_EQ(scan(keyboard)[0], 1U << 3);
  keyboard.setKey("ControlRight", false);
  keyboard.setKey("AltLeft", true);
  EXPECT_EQ(scan(keyboard)[0], 1U << 5);
}

TEST(KeyboardPyramid, AnUnknownKeyIsRefused) {
  KeyboardPyramid keyboard;
  EXPECT_FALSE(keyboard.setKey("MediaPlayPause", true));
  for (const std::uint8_t row : scan(keyboard)) EXPECT_EQ(row, 0);
}

TEST(KeyboardPyramid, ResetRewindsTheRowAndColumnButKeepsTheKeys) {
  KeyboardPyramid keyboard;
  keyboard.setKey("Tab", true); /* 第 0 行列 1 */
  keyboard.write(0x07);
  static_cast<void>(keyboard.read());
  keyboard.reset();
  EXPECT_EQ(readOnes(keyboard), 1U << 1);
}

TEST(KeyboardPyramid, PeekReadsTheSameValueWithoutMovingTheColumn) {
  KeyboardPyramid keyboard;
  keyboard.setKey("ShiftLeft", true); /* 第 0 行列 0 */
  EXPECT_EQ(keyboard.peek(), BIT);
  EXPECT_EQ(keyboard.peek(), BIT);
  EXPECT_EQ(keyboard.read(), BIT);
  EXPECT_EQ(keyboard.peek(), 0);
}

TEST(KeyboardPyramid, EveryKeyOfThePyramidMatrixCanBeReached) {
  /* 键位表里每个键各按一次，矩阵里恰好多出这个键的一位（同一位置的左右键算一个）。 */
  const char* names[] = {"ShiftLeft", "Tab", "Backquote", "ControlLeft", "CapsLock", "AltLeft", "Space", "Escape", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
                         "KeyA", "KeyB", "KeyC", "KeyD", "KeyE", "KeyF", "KeyG", "KeyH", "KeyI", "KeyJ", "KeyK", "KeyL", "KeyM", "KeyN", "KeyO", "KeyP", "KeyQ", "KeyR", "KeyS", "KeyT", "KeyU",
                         "KeyV", "KeyW", "KeyX", "KeyY", "KeyZ", "Digit0", "Digit1", "Digit2", "Digit3", "Digit4", "Digit5", "Digit6", "Digit7", "Digit8", "Digit9", "Enter", "Backspace",
                         "Minus", "Equal", "BracketLeft", "BracketRight", "Backslash", "Semicolon", "Quote", "Comma", "Period", "Slash", "Delete", "End", "Insert", "PageDown", "PageUp", "Home",
                         "ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", "PrintScreen", "ScrollLock", "Pause", "NumLock", "NumpadAdd", "NumpadSubtract", "NumpadMultiply", "NumpadDivide",
                         "NumpadDecimal", "NumpadEnter", "Numpad0", "Numpad1", "Numpad2", "Numpad3", "Numpad4", "Numpad5", "Numpad6", "Numpad7", "Numpad8", "Numpad9"};
  for (const char* name : names) {
    KeyboardPyramid keyboard;
    ASSERT_TRUE(keyboard.setKey(name, true)) << name;
    unsigned bits = 0;
    for (const std::uint8_t row : scan(keyboard)) {
      for (unsigned column = 0; column < 8; ++column) bits += (row >> column) & 1U;
    }
    EXPECT_EQ(bits, 1U) << name;
  }
}

TEST(KeyboardPyramid, ZechengCommandZeroGoesToRowZeroAndEachReadReturnsTheNextKey) {
  KeyboardPyramid keyboard(Protocol::Zecheng);
  keyboard.setKey("KeyA", true);
  keyboard.setKey("Digit1", true);
  keyboard.write(0x00);
  EXPECT_EQ(readOnes(keyboard, 9), 0b000001010U) << "第 0 行的 A 在列 1，1 在列 3，第 9 次没有键";
}

TEST(KeyboardPyramid, ZechengStepsTheRowWithThreeAfterFiveAndWithSixAfterZero) {
  KeyboardPyramid keyboard(Protocol::Zecheng);
  keyboard.setKey("KeyD", true); /* 第 1 行列 1 */
  keyboard.write(0x05);
  keyboard.write(0x03);
  EXPECT_EQ(readOnes(keyboard), 1U << 1) << "$05 之后 $03 换到第 1 行";
  keyboard.write(0x00);
  keyboard.write(0x03);
  EXPECT_EQ(readOnes(keyboard), 0U) << "$00 之后 $03 只让列回到 0，仍在第 0 行";
  keyboard.write(0x06);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard), 1U << 1) << "$00 之后 $06 换到第 1 行";
}

TEST(KeyboardPyramid, ZechengRewindsTheColumnWithTwoAndSeven) {
  KeyboardPyramid keyboard(Protocol::Zecheng);
  keyboard.setKey("KeyZ", true); /* 第 0 行列 0 */
  keyboard.write(0x00);
  readOnes(keyboard, 3);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard, 1), 1U);
  readOnes(keyboard, 3);
  keyboard.write(0x07);
  EXPECT_EQ(readOnes(keyboard, 1), 1U);
}

TEST(KeyboardPyramid, ZechengRowsPastTenCannotBeRead) {
  KeyboardPyramid keyboard(Protocol::Zecheng);
  keyboard.setKey("KeyZ", true); /* 第 0 行列 0 */
  keyboard.write(0x05);
  for (int index = 0; index < 11; ++index) keyboard.write(0x03);
  EXPECT_EQ(readOnes(keyboard), 0U) << "第 11 行读不到键";
}

TEST(KeyboardPyramid, ZechengRowsWrapAroundPastTwelve) {
  KeyboardPyramid keyboard(Protocol::Zecheng);
  keyboard.setKey("KeyZ", true); /* 第 0 行列 0 */
  keyboard.write(0x05);
  for (int index = 0; index < 13; ++index) keyboard.write(0x03);
  keyboard.write(0x02);
  EXPECT_EQ(readOnes(keyboard, 1), 1U) << "过了第 12 行回到第 0 行";
}

TEST(KeyboardPyramid, KingwonKeysReadAsZeroAndIdleReadsAsOne) {
  KeyboardPyramid keyboard(Protocol::Kingwon);
  keyboard.setKey("KeyA", true); /* 第 0 行列 1 */
  keyboard.write(0x07);
  EXPECT_EQ(keyboard.read(), BIT) << "列 0 的 Z 没按";
  EXPECT_EQ(keyboard.read(), 0) << "列 1 的 A 按下";
}

TEST(KeyboardPyramid, KingwonUsesItsOwnCommands) {
  KeyboardPyramid keyboard(Protocol::Kingwon);
  keyboard.setKey("KeyC", true); /* 第 1 行列 0 */
  keyboard.write(0x07);
  keyboard.write(0x05);
  static_cast<void>(keyboard.read());
  keyboard.write(0x04);
  EXPECT_EQ(keyboard.read(), 0) << "$05 换到第 1 行，$04 让列回到 0";
  keyboard.write(0x03);
  keyboard.write(0x04);
  EXPECT_EQ(keyboard.read(), 0) << "$03 对金旺写法没有作用，仍在第 1 行";
}

TEST(KeyboardPyramid, KingwonCannotReadPastRowNine) {
  KeyboardPyramid keyboard(Protocol::Kingwon);
  keyboard.setKey("NumpadAdd", true); /* 第 10 行列 0 */
  keyboard.write(0x07);
  for (int index = 0; index < 10; ++index) keyboard.write(0x05);
  EXPECT_EQ(readOnes(keyboard), 0b11111111U) << "第 10 行读不到键，位 1 恒为 1";
}

TEST(KeyboardPyramid, ZechengKeypadDigitsShareThePositionsOfTheCursorAndEditKeys) {
  KeyboardPyramid keyboard(Protocol::Zecheng);
  struct Case {
    const char* code;
    int row;
    unsigned column;
  };
  const Case cases[] = {{"Numpad1", 6, 0}, {"Numpad4", 6, 1}, {"Numpad7", 6, 2}, {"Numpad3", 7, 0},       {"Numpad6", 7, 1},
                        {"Numpad9", 7, 2}, {"Numpad2", 7, 4}, {"Numpad8", 7, 6}, {"Numpad0", 8, 4},       {"NumpadDecimal", 8, 0}};
  for (const Case& item : cases) {
    keyboard.releaseAll();
    ASSERT_TRUE(keyboard.setKey(item.code, true)) << item.code;
    keyboard.write(0x05);
    for (int row = 0; row < item.row; ++row) keyboard.write(0x03);
    keyboard.write(0x02);
    EXPECT_EQ(readOnes(keyboard), 1U << item.column) << item.code;
  }
}

TEST(KeyboardPyramid, ZechengModifiersShareOneKey) {
  KeyboardPyramid keyboard(Protocol::Zecheng);
  EXPECT_TRUE(keyboard.setKey("ShiftRight", true));
  keyboard.write(0x00);
  EXPECT_EQ(readOnes(keyboard), 0b00010000U);
}

TEST(KeyboardPyramid, ZechengRefusesUnknownKeys) {
  KeyboardPyramid keyboard(Protocol::Zecheng);
  EXPECT_FALSE(keyboard.setKey("MediaPlay", true));
  keyboard.write(0x00);
  EXPECT_EQ(readOnes(keyboard), 0U);
}

}  /* namespace */
