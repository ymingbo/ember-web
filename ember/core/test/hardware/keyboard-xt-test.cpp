/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-xt-test.cpp
 * 说明：XT 键盘的测试：每帧同步选出扫描码最小的键、松开码只报一次、报过松开码的下一帧不报、
 *       上电后不报多余的松开码、两个半字节的命令与读出值、扩展键与原键共用扫描码。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：报告只经程序看得到的读口观察：
 *       写 $05 后读 $4017 得到高半字节，写 $07 后读 $4017 得到低半字节；
 *       期望值是按头文件写明的编码算出的读数。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <utility>

#include "logic/hardware/keyboard-xt/keyboard-xt.hpp"

namespace {

using ember::logic::hardware::KeyboardXt;
using Reading = std::pair<std::uint8_t, std::uint8_t>;

/** 按程序的做法取一次报告：两个半字节的读数，取完回到空闲。 */
Reading readReport(KeyboardXt& keyboard) {
  keyboard.write(0x05);
  const std::uint8_t high = keyboard.read4017();
  keyboard.write(0x07);
  const std::uint8_t low = keyboard.read4017();
  keyboard.write(0x06);
  return {high, low};
}

/** 没有报告时两个半字节都读出 0。 */
constexpr Reading NOTHING{0x00, 0x00};
/** 几个扫描码的读数。 */
constexpr Reading DIGIT_1{0x1F, 0x1A};
constexpr Reading KEY_A{0x1D, 0x02};
constexpr Reading KEY_A_RELEASED{0x0D, 0x02};
constexpr Reading KEY_B{0x19, 0x1E};
constexpr Reading NUMPAD_8{0x17, 0x0E};

TEST(KeyboardXt, TheSmallestScanCodeOfTheHeldKeysIsReported) {
  KeyboardXt keyboard;
  keyboard.setKey("KeyA", true);
  keyboard.setKey("Digit1", true);
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), DIGIT_1) << "1 的扫描码 $02 比 A 的 $1E 小";
}

TEST(KeyboardXt, ReleasingTheKeysReportsTheBreakCodeOnce) {
  KeyboardXt keyboard;
  keyboard.setKey("KeyA", true);
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), KEY_A);
  keyboard.setKey("KeyA", false);
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), KEY_A_RELEASED) << "松开码是扫描码加位 7";
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), NOTHING) << "松开码只报一次";
}

TEST(KeyboardXt, TheFrameRightAfterABreakCodeReportsNothing) {
  KeyboardXt keyboard;
  keyboard.setKey("KeyA", true);
  keyboard.sync();
  keyboard.setKey("KeyA", false);
  keyboard.sync();
  keyboard.setKey("KeyB", true);
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), NOTHING) << "紧接着松开码的那一帧不报";
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), KEY_B);
}

TEST(KeyboardXt, AKeyPressedAfterSomeIdleFramesIsReportedAtOnce) {
  KeyboardXt keyboard;
  keyboard.setKey("KeyA", true);
  keyboard.sync();
  keyboard.setKey("KeyA", false);
  keyboard.sync();
  keyboard.sync();
  keyboard.sync();
  keyboard.setKey("KeyB", true);
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), KEY_B);
}

TEST(KeyboardXt, NothingIsReportedAfterPowerOnUntilAKeyIsPressed) {
  KeyboardXt keyboard;
  keyboard.reset();
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), NOTHING) << "上电后没有按过的键，不报松开码";
}

TEST(KeyboardXt, TheHandshakeBitIsSetOnlyAfterBothNibblesWereAskedFor) {
  KeyboardXt keyboard;
  keyboard.setKey("KeyA", true);
  keyboard.sync();
  keyboard.write(0x05);
  EXPECT_EQ(keyboard.read4016(), 0x00);
  keyboard.write(0x07);
  EXPECT_EQ(keyboard.read4016(), 0x02);
  keyboard.write(0x06);
  EXPECT_EQ(keyboard.read4016(), 0x00);
  EXPECT_EQ(keyboard.read4017(), 0x00) << "空闲时读不到半字节";
}

TEST(KeyboardXt, ExtendedKeysShareTheScanCodeOfTheirPlainKeys) {
  KeyboardXt keyboard;
  EXPECT_TRUE(keyboard.setKey("ArrowUp", true));
  keyboard.sync();
  EXPECT_EQ(readReport(keyboard), NUMPAD_8) << "方向键上与小键盘 8 共用扫描码";
  EXPECT_FALSE(keyboard.setKey("MediaPlay", true));
  EXPECT_FALSE(keyboard.setKey("PrintScreen", true)) << "发特别序列的键不在 XT 键盘上";
}

}  /* namespace */
