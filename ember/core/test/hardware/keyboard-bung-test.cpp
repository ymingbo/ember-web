/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-bung-test.cpp
 * 说明：邦谷 AT 键盘接口的测试：键位到扫描码的映射、按下与松开的编码、按住重复、
 *       没有松开码的软盘、方向键借用小键盘的码、状态寄存器、中断请求、主机发命令的应答。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：测试台扮演主机：一个 CPU 周期一个 CPU 周期地推进调度器，按键盘翻转的时钟边沿读写数据位。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <vector>

#include "logic/hardware/keyboard-bung/keyboard-bung.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"

namespace {

using ember::logic::hardware::KeyboardBung;
using ember::logic::hardware::MasterScheduler;

constexpr ember::contracts::hardware::MasterTime CYCLE = 15;
constexpr std::uint8_t BREAK_PREFIX = 0xF0;

/** 测试台。 */
struct Rig {
  Rig() : keyboard(scheduler, CYCLE) {
    keyboard.requestChanged = [this](bool raise) { requests.push_back(raise); };
    scheduler.advance(10 * CYCLE);
  }

  /**
   * 主机把两根线都放开，等键盘发一个字节：按下降沿读数据位，
   * 检查起始位、奇校验与停止位；超时返回空。
   */
  std::optional<std::uint8_t> receive() {
    keyboard.writeControl(0x03);
    std::vector<unsigned> bits;
    bool previous = keyboard.clockLine();
    for (unsigned cycle = 0; cycle < 20000 && bits.size() < 11; ++cycle) {
      scheduler.advance(CYCLE);
      const bool level = keyboard.clockLine();
      if (previous && !level) bits.push_back(keyboard.dataLine() ? 1U : 0U);
      previous = level;
    }
    if (bits.size() < 11 || bits[0] != 0 || bits[10] != 1) return std::nullopt;
    std::uint8_t value = 0;
    unsigned ones = bits[9];
    for (unsigned index = 0; index < 8; ++index) {
      value = static_cast<std::uint8_t>(value | (bits[1 + index] << index));
      ones += bits[1 + index];
    }
    if ((ones & 1U) == 0) return std::nullopt;
    return value;
  }

  /** 主机向键盘发一个命令字节，发到键盘应答（拉低数据线）为止。 */
  void send(std::uint8_t command) {
    std::vector<unsigned> bits;
    unsigned ones = 0;
    for (unsigned index = 0; index < 8; ++index) {
      bits.push_back((command >> index) & 1U);
      ones += bits.back();
    }
    bits.push_back((ones & 1U) == 0 ? 1U : 0U);
    bits.push_back(1U);
    keyboard.writeControl(0x01);
    scheduler.advance(4 * CYCLE);
    keyboard.writeControl(0x02);
    std::size_t next = 0;
    unsigned risingAfterStop = 0;
    bool previous = keyboard.clockLine();
    for (unsigned cycle = 0; cycle < 30000 && risingAfterStop < 2; ++cycle) {
      scheduler.advance(CYCLE);
      const bool level = keyboard.clockLine();
      if (previous && !level && next < bits.size()) keyboard.writeControl(static_cast<std::uint8_t>(0x02U | bits[next++]));
      if (!previous && level && next == bits.size()) ++risingAfterStop;
      previous = level;
    }
  }

  /** 按下一个键并让键盘检测一次。 */
  void press(std::uint8_t scanCode) {
    keyboard.setKey(scanCode, true);
    keyboard.pollFrame(true);
  }

  MasterScheduler scheduler;
  KeyboardBung keyboard;
  std::vector<bool> requests;
};

TEST(KeyboardBung, PhysicalKeysMapToSetOneScanCodesAndExtendedKeysHaveTheTopBit) {
  EXPECT_EQ(KeyboardBung::scanCodeFor("Escape"), 0x01);
  EXPECT_EQ(KeyboardBung::scanCodeFor("KeyA"), 0x1E);
  EXPECT_EQ(KeyboardBung::scanCodeFor("Enter"), 0x1C);
  EXPECT_EQ(KeyboardBung::scanCodeFor("ArrowRight"), 0xCD) << "扩展键的码不小于 $80";
  EXPECT_EQ(KeyboardBung::scanCodeFor("NoSuchKey"), std::nullopt);
}

TEST(KeyboardBung, AKeyPressIsSentAsItsSetTwoCodeAndTheReleaseAsBreakPlusCode) {
  Rig rig;
  rig.keyboard.setKey(0x1E, true);
  EXPECT_EQ(rig.keyboard.queued(), 0U) << "按键变化要等每帧检测才报告";
  rig.keyboard.pollFrame(true);
  EXPECT_TRUE(rig.keyboard.requesting());
  EXPECT_EQ(rig.receive(), 0x1C);
  rig.keyboard.setKey(0x1E, false);
  rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.receive(), BREAK_PREFIX);
  EXPECT_EQ(rig.receive(), 0x1C);
}

TEST(KeyboardBung, DisksThatNeedNoReleaseCodesGetOnlyThePressedKeys) {
  Rig rig;
  rig.keyboard.setKey(0x1E, true);
  rig.keyboard.pollFrame(false);
  EXPECT_EQ(rig.keyboard.queued(), 1U);
  rig.keyboard.setKey(0x1E, false);
  rig.keyboard.pollFrame(false);
  EXPECT_EQ(rig.keyboard.queued(), 1U) << "不报松开";
  for (unsigned frame = 0; frame < 60; ++frame) rig.keyboard.pollFrame(false);
  EXPECT_EQ(rig.keyboard.queued(), 1U);
}

TEST(KeyboardBung, AHeldKeyRepeatsAfterHalfASecondThenEveryHundredMilliseconds) {
  Rig rig;
  rig.press(0x1E);
  EXPECT_EQ(rig.keyboard.queued(), 1U);
  for (unsigned frame = 1; frame < 30; ++frame) rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.keyboard.queued(), 1U) << "按住不到 600 毫秒不重复";
  rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.keyboard.queued(), 4U) << "重复一次发按下码、松开前缀、按下码";
  for (unsigned frame = 0; frame < 4; ++frame) rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.keyboard.queued(), 4U);
  rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.keyboard.queued(), 7U);
}

TEST(KeyboardBung, ModifierKeysDoNotRepeat) {
  Rig rig;
  rig.press(0x2A);
  EXPECT_EQ(rig.keyboard.queued(), 1U);
  for (unsigned frame = 0; frame < 120; ++frame) rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.keyboard.queued(), 1U);
}

TEST(KeyboardBung, AModifierPressedInTheSameFrameIsSentBeforeTheKeyAndReleasedAfterIt) {
  Rig rig;
  rig.keyboard.setKey(0x1E, true);
  rig.keyboard.setKey(0x2A, true);
  rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.receive(), 0x12) << "左 Shift 先到";
  EXPECT_EQ(rig.receive(), 0x1C);
  rig.keyboard.setKey(0x1E, false);
  rig.keyboard.setKey(0x2A, false);
  rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.receive(), BREAK_PREFIX);
  EXPECT_EQ(rig.receive(), 0x1C) << "字母的松开码先到";
  EXPECT_EQ(rig.receive(), BREAK_PREFIX);
  EXPECT_EQ(rig.receive(), 0x12);
}

TEST(KeyboardBung, NavigationKeysBorrowTheKeypadCodesWithoutAPrefix) {
  Rig rig;
  rig.press(0xC8);
  EXPECT_EQ(rig.keyboard.queued(), 1U);
  EXPECT_EQ(rig.receive(), 0x75) << "方向键上用小键盘 8 的码";
}

TEST(KeyboardBung, KeysWithoutASetTwoCodeAreIgnored) {
  Rig rig;
  rig.press(0x56);
  EXPECT_EQ(rig.keyboard.queued(), 0U);
  EXPECT_FALSE(rig.keyboard.requesting());
}

TEST(KeyboardBung, TheStatusRegisterShowsTheLinesAndClearsTheRequest) {
  Rig rig;
  rig.keyboard.writeControl(0x2C);
  rig.press(0x1E);
  ASSERT_TRUE(rig.keyboard.requesting());
  const std::uint8_t status = rig.keyboard.readStatus();
  EXPECT_EQ(status & 0xFC, 0xC0 | 0x2C) << "位 7、6 恒为 1，位 5-2 是控制寄存器的值";
  EXPECT_FALSE(rig.keyboard.requesting());
  EXPECT_EQ(rig.requests, (std::vector<bool>{true, false}));
}

TEST(KeyboardBung, BothLinesAreHighWhenIdleAndTheClockRisesHalfAPeriodAfterTheHostLetsGo) {
  Rig rig;
  EXPECT_TRUE(rig.keyboard.clockLine());
  EXPECT_TRUE(rig.keyboard.dataLine());
  rig.keyboard.writeControl(0x01);
  EXPECT_FALSE(rig.keyboard.clockLine()) << "主机拉低时钟线时读到低电平";
  rig.keyboard.writeControl(0x03);
  rig.scheduler.advance(2 * CYCLE);
  EXPECT_FALSE(rig.keyboard.clockLine()) << "放开后要等半个周期才升回高";
  EXPECT_TRUE(rig.keyboard.dataLine());
  rig.scheduler.advance(64 * CYCLE);
  EXPECT_TRUE(rig.keyboard.clockLine());
}

TEST(KeyboardBung, AnotherKeyRaisesTheRequestAgainAfterItWasCleared) {
  Rig rig;
  rig.press(0x1E);
  rig.keyboard.clearRequest();
  rig.press(0x1F);
  EXPECT_TRUE(rig.keyboard.requesting());
  EXPECT_EQ(rig.requests, (std::vector<bool>{true, false, true}));
}

TEST(KeyboardBung, TheResetCommandIsAnsweredWithAcknowledgeAndSelfTestPassed) {
  Rig rig;
  rig.send(0xFF);
  EXPECT_EQ(rig.keyboard.queued(), 2U);
  EXPECT_EQ(rig.receive(), 0xFA);
  EXPECT_EQ(rig.receive(), 0xAA);
}

TEST(KeyboardBung, TheResetCommandDropsWhatWasWaitingToBeSent) {
  Rig rig;
  rig.press(0x1E);
  rig.press(0x1F);
  ASSERT_EQ(rig.keyboard.queued(), 2U);
  rig.send(0xFF);
  EXPECT_EQ(rig.receive(), 0xFA);
  EXPECT_EQ(rig.receive(), 0xAA);
  EXPECT_EQ(rig.keyboard.queued(), 0U);
}

TEST(KeyboardBung, TheEchoCommandIsEchoed) {
  Rig rig;
  rig.send(0xEE);
  EXPECT_EQ(rig.receive(), 0xEE);
}

TEST(KeyboardBung, TheTypematicCommandIsAnsweredOnceBothBytesHaveArrived) {
  Rig rig;
  rig.send(0xF3);
  EXPECT_EQ(rig.keyboard.queued(), 0U) << "参数字节还没有到";
  rig.send(0x20);
  EXPECT_EQ(rig.receive(), 0xFA);
  EXPECT_EQ(rig.keyboard.queued(), 0U);
}

TEST(KeyboardBung, OtherCommandsAreNotAnswered) {
  Rig rig;
  rig.send(0xF2);
  EXPECT_EQ(rig.keyboard.queued(), 0U);
}

TEST(KeyboardBung, AResetReleasesEveryKeyOnPowerUp) {
  Rig rig;
  rig.keyboard.setKey(0x1E, true);
  rig.keyboard.reset(true);
  rig.keyboard.pollFrame(true);
  EXPECT_EQ(rig.keyboard.queued(), 0U) << "上电后键全部松开，没有变化要报告";
}

}  // namespace
