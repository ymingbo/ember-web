/*
 * ------------------------------------------------------------------------
 * 名称：sb97-state-test.cpp
 * 说明：小霸王 97 的整机存档与读档测试：
 *       存档后继续运行与读档后重新运行得到完全相同的状态、画面与声音，
 *       读档后立即再存字节相同，换了盘片或没有通电的存档被拒绝。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：用合成的 BIOS 里手写的小程序（复位向量指向 $FF00）：启动时给软驱控制器发命令、
 *       给语音芯片送码流、打开方波，主循环里计数、
 *       扫描键盘并把计数写进 DMC 与名称表；存档点选在一帧中间。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "bootstrap/machines/sb97/sb97.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/input-event.hpp"
#include "fc-test-support.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::Sb97Board;
using ember::bootstrap::Sb97Machine;
using ember::logic::hardware::StandardFloppyDrive;
using ember::test::Assembler;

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

/** 有动静的程序，放在最后一页的 $FF00。 */
std::vector<std::uint8_t> busyProgram() {
  Assembler main(0xFF00);
  main.ldaImm(0x1C).staAbs(0x5501);  // 软驱：马达开、不复位
  main.ldaImm(0x0A).staAbs(0x5505);  // 软驱命令：读扇区标识
  main.ldaImm(0x00).staAbs(0x5505);
  main.ldaImm(0x0A).staAbs(0x5300);  // 语音：命令字节与几个码流字节
  main.ldaImm(0x5B).staAbs(0x5300);
  main.ldaImm(0x3C).staAbs(0x5300);
  main.ldaImm(0x81).staAbs(0x5300);
  main.ldaImm(0x01).staAbs(0x4015);  // 方波 1
  main.ldaImm(0x9F).staAbs(0x4000);
  main.ldaImm(0x40).staAbs(0x4002);
  main.ldaImm(0x08).staAbs(0x4003);
  main.ldaImm(0x1E).staAbs(0x2001);  // 显示背景与精灵
  const std::uint16_t loop = main.here();
  main.incAbs(0x10).bne(loop).incAbs(0x11);
  main.ldaAbs(0x11).staAbs(0x0300).staAbs(0x4011);
  main.ldaImm(0x05).staAbs(0x4016);  // 键盘：回到起点，再走一个位置
  main.ldaImm(0x04).staAbs(0x4016);
  main.ldaAbs(0x4017).staAbs(0x0301);
  main.ldaImm(0x20).staAbs(0x2006);  // 把计数写进名称表
  main.ldaImm(0x00).staAbs(0x2006);
  main.ldaAbs(0x11).staAbs(0x2007);
  main.jmp(loop);
  return main.bytes();
}

std::vector<std::uint8_t> biosWithProgram() {
  std::vector<std::uint8_t> bios(Sb97Board::ROM_SIZE, 0xEA);
  const std::size_t vectors = Sb97Board::WINDOW_PAGE_SIZE - 6;
  for (std::size_t vector = 0; vector < 3; ++vector) {
    bios[vectors + vector * 2] = 0x00;
    bios[vectors + vector * 2 + 1] = 0xFF;
  }
  const auto program = busyProgram();
  std::copy(program.begin(), program.end(), bios.begin() + static_cast<std::ptrdiff_t>(Sb97Board::WINDOW_PAGE_SIZE - 0x100));
  return bios;
}

std::vector<std::uint32_t> pixelsOf(const Sb97Machine& machine) {
  const hw::FrameBuffer frame = machine.frame();
  return {frame.pixels.begin(), frame.pixels.end()};
}

std::vector<float> drainAudio(Sb97Machine& machine) {
  std::vector<float> samples;
  machine.takeAudio(samples);
  return samples;
}

/** 装好盘片、按着一个键并通电的主机。 */
struct Rig {
  Rig() : drive(std::make_shared<StandardFloppyDrive>()), machine(biosWithProgram(), nullptr, drive) {
    drive->insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, "games/a.img");
    machine.powerOn();
    machine.input(hw::KeyInput{"KeyA", true});
  }
  std::shared_ptr<StandardFloppyDrive> drive;
  Sb97Machine machine;
};

TEST(Sb97MachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGave) {
  Rig rig;
  Sb97Machine& machine = rig.machine;
  machine.runFrame();
  machine.runFrame();
  machine.run(26'601'712 / 60 / 3);
  drainAudio(machine);
  const std::vector<std::uint8_t> saved = machine.saveState();

  for (int frame = 0; frame < 5; ++frame) machine.runFrame();
  const std::vector<std::uint8_t> expectedState = machine.saveState();
  const std::vector<std::uint32_t> expectedPixels = pixelsOf(machine);
  const std::vector<float> expectedAudio = drainAudio(machine);
  ASSERT_NE(expectedState, saved) << "又运行了 5 帧，状态应当变了";
  ASSERT_FALSE(expectedAudio.empty());

  machine.loadState(saved);
  EXPECT_EQ(machine.saveState(), saved) << "读档后立即再存，字节应当相同";
  drainAudio(machine);
  for (int frame = 0; frame < 5; ++frame) machine.runFrame();
  EXPECT_EQ(machine.saveState(), expectedState);
  EXPECT_EQ(pixelsOf(machine), expectedPixels);
  EXPECT_EQ(drainAudio(machine), expectedAudio);
}

TEST(Sb97MachineState, RefusesWhilePoweredOffAndRejectsABrokenSave) {
  Sb97Machine machine(biosWithProgram());
  EXPECT_TRUE(machine.supportsState());
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(machine.saveState()); }), std::string(hw::ERROR_STATE_UNSUPPORTED));

  machine.powerOn();
  machine.runFrame();
  const std::vector<std::uint8_t> saved = machine.saveState();
  const std::vector<std::uint8_t> truncated(saved.begin(), saved.begin() + static_cast<std::ptrdiff_t>(saved.size() / 2));
  EXPECT_EQ(errorCodeOf([&] { machine.loadState(truncated); }), std::string(hw::ERROR_STATE_CORRUPT));
}

TEST(Sb97MachineState, TheDiskInTheDriveMustBeTheOneThatWasThereWhenSaving) {
  Rig rig;
  rig.machine.runFrame();
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  // 程序在存档之后写了盘：还是同一张盘，可以读档
  rig.drive->writeByte(100, 0x42);
  EXPECT_NO_THROW(rig.machine.loadState(saved));

  // 换了一张盘（来源不同）、取出了盘片：拒绝
  rig.drive->insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, "games/b.img");
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
  rig.drive->ejectImage();
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
}

}  // namespace
