/*
 * ------------------------------------------------------------------------
 * 名称：fc-state-test.cpp
 * 说明：状态流与 fc 主机型号的存档、读档测试：状态流的读写与损坏检测，
 *       存档后继续运行与读档后重新运行得到完全相同的状态、画面与声音，读档后立即再存字节相同，
 *       断电时、有设备的卡带与损坏的存档被拒绝。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：用手写的小程序经 iNES 解析与 nrom 插件装配成卡带；程序同时用到 NMI、PPU 渲染与 APU 方波，
 *       存档点选在一帧中间，使调度器里有待处理的事件。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "fc-test-support.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::test::Assembler;
using ember::test::FcRig;
using ember::test::makeNromFile;

/** 调用并取出错误码；没有抛出时返回空串。 */
template <typename Function>
std::string errorCodeOf(Function&& call) {
  try {
    call();
  } catch (const ember::shared::CoreError& error) {
    return error.code();
  }
  return {};
}

/**
 * 有动静的程序：打开 PPU 渲染与 NMI，APU 的方波发声；
 * 主循环让 $10、$11 组成的 16 位计数一直增加，NMI 处理程序把 $20 加一并用计数改写水平滚动。
 */
std::vector<std::uint8_t> busyProgram() {
  Assembler main(0x8000);
  main.ppuWrite(0x3F00, 0x16);
  main.ldaImm(0x01).staAbs(0x4015);
  main.ldaImm(0xBF).staAbs(0x4000);
  main.ldaImm(0x60).staAbs(0x4002);
  main.ldaImm(0x08).staAbs(0x4003);
  main.ldaImm(0x1E).staAbs(0x2001);
  main.ldaImm(0x80).staAbs(0x2000);
  const std::uint16_t loop = main.here();
  main.incAbs(0x10).bne(loop).incAbs(0x11).jmp(loop);
  Assembler nmi(0x8100);
  nmi.incAbs(0x20).ldaAbs(0x11).staAbs(0x2005).ldaImm(0).staAbs(0x2005).rti();
  return makeNromFile(main, &nmi);
}

/** 画面的像素拷贝。 */
std::vector<std::uint32_t> pixelsOf(FcRig& rig) {
  const hw::FrameBuffer frame = rig.machine.frame();
  return {frame.pixels.begin(), frame.pixels.end()};
}

/** 取走并返回声音的采样。 */
std::vector<float> drainAudio(FcRig& rig) {
  std::vector<float> samples;
  rig.machine.takeAudio(samples);
  return samples;
}

TEST(StateStream, ValuesComeBackInTheOrderTheyWereWritten) {
  hw::StateWriter out;
  out.section(hw::stateTag("TEST"));
  out.u8(0xAB);
  out.u16(0xBEEF);
  out.u32(0xDEADBEEF);
  out.u64(0x0123456789ABCDEFULL);
  out.i32(-12345);
  out.i64(-1234567890123LL);
  out.boolean(true);
  out.f64(-0.125);
  out.text("你好");
  out.block(std::vector<std::uint8_t>{1, 2, 3});

  hw::StateReader in(out.data());
  in.section(hw::stateTag("TEST"));
  EXPECT_EQ(in.u8(), 0xAB);
  EXPECT_EQ(in.u16(), 0xBEEF);
  EXPECT_EQ(in.u32(), 0xDEADBEEFU);
  EXPECT_EQ(in.u64(), 0x0123456789ABCDEFULL);
  EXPECT_EQ(in.i32(), -12345);
  EXPECT_EQ(in.i64(), -1234567890123LL);
  EXPECT_TRUE(in.boolean());
  EXPECT_EQ(in.f64(), -0.125);
  EXPECT_EQ(in.text(), "你好");
  EXPECT_EQ(in.block(), (std::vector<std::uint8_t>{1, 2, 3}));
  EXPECT_NO_THROW(in.finish());
}

TEST(StateStream, ReadingPastTheEndAWrongTagOrLeftoverBytesIsCorrupt) {
  hw::StateWriter out;
  out.section(hw::stateTag("TEST"));
  out.u8(1);

  hw::StateReader wrongTag(out.data());
  EXPECT_EQ(errorCodeOf([&] { wrongTag.section(hw::stateTag("NOPE")); }), std::string(hw::ERROR_STATE_CORRUPT));

  hw::StateReader tooShort(out.data());
  tooShort.section(hw::stateTag("TEST"));
  tooShort.u8();
  EXPECT_EQ(errorCodeOf([&] { tooShort.u8(); }), std::string(hw::ERROR_STATE_CORRUPT));

  hw::StateReader leftover(out.data());
  leftover.section(hw::stateTag("TEST"));
  EXPECT_EQ(errorCodeOf([&] { leftover.finish(); }), std::string(hw::ERROR_STATE_CORRUPT));

  const std::vector<std::uint8_t> hugeCountBytes{0xFF, 0xFF, 0xFF, 0xFF};
  hw::StateReader hugeCount(hugeCountBytes);
  EXPECT_EQ(errorCodeOf([&] { hugeCount.count(16); }), std::string(hw::ERROR_STATE_CORRUPT));
}

TEST(FcMachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGave) {
  FcRig rig(busyProgram());
  rig.runFrames(3);
  /* 停在一帧的中间：调度器里还有待处理的事件。 */
  rig.machine.run(12 * 7777);
  drainAudio(rig);
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  rig.runFrames(5);
  const std::vector<std::uint8_t> expectedState = rig.machine.saveState();
  const std::vector<std::uint32_t> expectedPixels = pixelsOf(rig);
  const std::vector<float> expectedAudio = drainAudio(rig);
  ASSERT_FALSE(expectedAudio.empty());
  ASSERT_NE(expectedState, saved) << "运行了 5 帧，状态应当变了";

  rig.machine.loadState(saved);
  EXPECT_EQ(rig.machine.saveState(), saved) << "读档后立即再存，字节应当相同";
  drainAudio(rig);
  rig.runFrames(5);
  EXPECT_EQ(rig.machine.saveState(), expectedState);
  EXPECT_EQ(pixelsOf(rig), expectedPixels);
  EXPECT_EQ(drainAudio(rig), expectedAudio);
}

TEST(FcMachineState, AStateCanBeLoadedByAnotherMachineWithTheSameCartridge) {
  FcRig first(busyProgram());
  first.runFrames(4);
  const std::vector<std::uint8_t> saved = first.machine.saveState();
  first.runFrames(3);

  FcRig second(busyProgram());
  second.machine.loadState(saved);
  second.runFrames(3);
  EXPECT_EQ(second.machine.saveState(), first.machine.saveState());
}

TEST(FcMachineState, ASavedStateRestoresTheClockAndTheCycleCount) {
  FcRig rig(busyProgram());
  rig.runFrames(2);
  const hw::MasterTime now = rig.machine.clock().now();
  const std::uint64_t cycles = rig.machine.cpuRegisters().cycles;
  const std::vector<std::uint8_t> saved = rig.machine.saveState();
  rig.runFrames(2);
  ASSERT_GT(rig.machine.clock().now(), now);

  rig.machine.loadState(saved);
  EXPECT_EQ(rig.machine.clock().now(), now);
  EXPECT_EQ(rig.machine.cpuRegisters().cycles, cycles);
}

TEST(FcMachineState, SavingWhilePoweredOffIsRefused) {
  FcRig rig(busyProgram());
  rig.machine.powerOff();
  EXPECT_EQ(errorCodeOf([&] { rig.machine.saveState(); }), std::string(hw::ERROR_STATE_UNSUPPORTED));
}

TEST(FcMachineState, ACorruptedOrTruncatedStateIsRefused) {
  FcRig rig(busyProgram());
  rig.runFrames(2);
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  std::vector<std::uint8_t> truncated(saved.begin(), saved.end() - 5);
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(truncated); }), std::string(hw::ERROR_STATE_CORRUPT));

  std::vector<std::uint8_t> wrongHeader = saved;
  wrongHeader[0] ^= 0xFFU;
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(wrongHeader); }), std::string(hw::ERROR_STATE_CORRUPT));

  std::vector<std::uint8_t> extra = saved;
  extra.push_back(0);
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(extra); }), std::string(hw::ERROR_STATE_CORRUPT));
}

}  // namespace
