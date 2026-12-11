/*
 * ------------------------------------------------------------------------
 * 名称：yuxing-state-test.cpp
 * 说明：裕兴学习机的整机存档与读档测试：
 *       存档后继续运行与读档后重新运行得到完全相同的状态、画面与声音，
 *       读档后立即再存字节相同，换了盘片或没有通电的存档被拒绝。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：用合成的 ROM 里手写的小程序（复位向量指向 $FF00，复位后 $8000 起是 ROM 的第 0 个 32K）：
 *       启动时给软驱控制器发命令、给语音芯片送码流、选键盘行、打开方波，
 *       主循环里计数、读写输入口（鼠标）并把计数写进 DMC 与名称表；
 *       存档点选在一帧中间，存档前动过鼠标与按键。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "bootstrap/machines/yuxing/yuxing.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/input-event.hpp"
#include "fc-test-support.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::YuxingBoard;
using ember::bootstrap::YuxingMachine;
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

/** 有动静的程序，放在 $FF00。 */
std::vector<std::uint8_t> busyProgram() {
  Assembler main(0xFF00);
  main.ldaImm(0x1C).staAbs(0x4201);  // 软驱：马达开、不复位
  main.ldaImm(0x0A).staAbs(0x4205);  // 软驱命令：读扇区标识
  main.ldaImm(0x00).staAbs(0x4205);
  main.ldaImm(0xFF).staAbs(0x4700);  // 语音：开始接收，再送几个半字节
  main.ldaImm(0xC3).staAbs(0x4700);
  main.ldaImm(0xC5).staAbs(0x4700);
  main.ldaImm(0xC1).staAbs(0x4700);
  main.ldaImm(0xC8).staAbs(0x4700);
  main.ldaImm(0x01).staAbs(0x4202);  // 键盘：选第 0 行
  main.ldaImm(0x01).staAbs(0x4015);  // 方波 1
  main.ldaImm(0x9F).staAbs(0x4000);
  main.ldaImm(0x40).staAbs(0x4002);
  main.ldaImm(0x08).staAbs(0x4003);
  main.ldaImm(0x1E).staAbs(0x2001);  // 显示背景与精灵
  const std::uint16_t loop = main.here();
  main.incAbs(0x10).bne(loop).incAbs(0x11);
  main.ldaAbs(0x11).staAbs(0x0300).staAbs(0x4011);
  main.ldaImm(0x01).staAbs(0x4016);  // 鼠标：写时钟线再读数据位
  main.ldaAbs(0x4016).staAbs(0x0301);
  main.ldaImm(0x00).staAbs(0x4016);
  main.ldaAbs(0x4017).staAbs(0x0302);
  main.ldaImm(0x20).staAbs(0x2006);  // 把计数写进名称表
  main.ldaImm(0x00).staAbs(0x2006);
  main.ldaAbs(0x11).staAbs(0x2007);
  main.jmp(loop);
  return main.bytes();
}

/** 合成的 ROM：第 0 个 32K 的 $7F00 放程序，三个向量都指向 $FF00。 */
std::vector<std::uint8_t> romWithProgram() {
  std::vector<std::uint8_t> rom(YuxingBoard::ROM_SIZE, 0xEA);
  const auto program = busyProgram();
  std::copy(program.begin(), program.end(), rom.begin() + 0x7F00);
  for (std::size_t vector = 0; vector < 3; ++vector) {
    rom[0x7FFA + vector * 2] = 0x00;
    rom[0x7FFA + vector * 2 + 1] = 0xFF;
  }
  return rom;
}

std::vector<std::uint32_t> pixelsOf(const YuxingMachine& machine) {
  const hw::FrameBuffer frame = machine.frame();
  return {frame.pixels.begin(), frame.pixels.end()};
}

std::vector<float> drainAudio(YuxingMachine& machine) {
  std::vector<float> samples;
  machine.takeAudio(samples);
  return samples;
}

/** 装好盘片、按着一个键、动过鼠标并通电的主机。 */
struct Rig {
  Rig() : drive(std::make_shared<StandardFloppyDrive>()), machine(romWithProgram(), nullptr, nullptr, drive) {
    drive->insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, "games/a.img");
    machine.powerOn();
    machine.input(hw::KeyInput{"KeyA", true});
    hw::MouseInput mouse;
    mouse.dx = 5;
    mouse.dy = -3;
    mouse.buttons = 1;
    machine.input(mouse);
  }
  std::shared_ptr<StandardFloppyDrive> drive;
  YuxingMachine machine;
};

TEST(YuxingMachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGave) {
  Rig rig;
  YuxingMachine& machine = rig.machine;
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

TEST(YuxingMachineState, RefusesWhilePoweredOffAndRejectsABrokenSave) {
  YuxingMachine machine(romWithProgram());
  EXPECT_TRUE(machine.supportsState());
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(machine.saveState()); }), std::string(hw::ERROR_STATE_UNSUPPORTED));

  machine.powerOn();
  machine.runFrame();
  const std::vector<std::uint8_t> saved = machine.saveState();
  const std::vector<std::uint8_t> truncated(saved.begin(), saved.begin() + static_cast<std::ptrdiff_t>(saved.size() / 2));
  EXPECT_EQ(errorCodeOf([&] { machine.loadState(truncated); }), std::string(hw::ERROR_STATE_CORRUPT));
}

TEST(YuxingMachineState, TheDiskInTheDriveMustBeTheOneThatWasThereWhenSaving) {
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
