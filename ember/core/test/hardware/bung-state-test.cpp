/*
 * ------------------------------------------------------------------------
 * 名称：bung-state-test.cpp
 * 说明：邦谷学习机的整机存档与读档测试：邦谷博士 PC Jr. 与 KW 两种 BIOS 下，
 *       存档后继续运行与读档后重新运行得到完全相同的
 *       状态、画面与声音，读档后立即再存字节相同，换了盘片或没有通电的存档被拒绝。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：用合成的 BIOS 里手写的小程序（复位向量指向 $F100）：启动时开行计数器、打开方波，
 *       主循环里计数、读写手柄口并把计数写进 DMC、
 *       名称表与主板 RAM；存档点选在一帧中间，存档前动过键盘与鼠标。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "bootstrap/machines/bung/bung.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/input-event.hpp"
#include "fc-test-support.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::BungBoard;
using ember::bootstrap::BungMachine;
using ember::logic::hardware::StandardFloppyDrive;
using ember::test::Assembler;

constexpr std::size_t PAGE = 0x1000;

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

/** 有动静的程序，放在 $F100。 */
std::vector<std::uint8_t> busyProgram() {
  Assembler main(0xF100);
  main.ldaImm(0x01).staAbs(0x4182);  // 行计数器模式
  main.ldaImm(0x01).staAbs(0x4015);  // 方波 1
  main.ldaImm(0x9F).staAbs(0x4000);
  main.ldaImm(0x40).staAbs(0x4002);
  main.ldaImm(0x08).staAbs(0x4003);
  main.ldaImm(0x1E).staAbs(0x2001);  // 显示背景与精灵
  const std::uint16_t loop = main.here();
  main.incAbs(0x10).bne(loop).incAbs(0x11);
  main.ldaAbs(0x11).staAbs(0x0300).staAbs(0x4011).staAbs(0x4800);
  main.ldaImm(0x01).staAbs(0x4016);  // 手柄口：锁存再读
  main.ldaImm(0x00).staAbs(0x4016);
  main.ldaAbs(0x4016).staAbs(0x0301);
  main.ldaImm(0x20).staAbs(0x2006);  // 把计数写进名称表
  main.ldaImm(0x00).staAbs(0x2006);
  main.ldaAbs(0x11).staAbs(0x2007);
  main.jmp(loop);
  return main.bytes();
}

/** 邦谷博士 PC Jr. 的 32K BIOS：最后一页的 $F100 放程序，向量指向它。 */
std::vector<std::uint8_t> standardBios() {
  std::vector<std::uint8_t> bios(BungBoard::ROM_SIZE, 0xEA);
  const auto program = busyProgram();
  std::copy(program.begin(), program.end(), bios.begin() + static_cast<std::ptrdiff_t>(BungBoard::ROM_SIZE - PAGE + 0x100));
  for (std::size_t vector = 0; vector < 3; ++vector) {
    bios[BungBoard::ROM_SIZE - 6 + vector * 2] = 0x00;
    bios[BungBoard::ROM_SIZE - 6 + vector * 2 + 1] = 0xF1;
  }
  return bios;
}

/** KW 的 128K BIOS：第 0 组最后一页的 $F100 放程序，向量指向它。 */
std::vector<std::uint8_t> kwBios() {
  std::vector<std::uint8_t> bios(BungBoard::KW_ROM_SIZE, 0xEA);
  const std::size_t groupLastPage = BungBoard::ROM_SIZE - PAGE;
  const auto program = busyProgram();
  std::copy(program.begin(), program.end(), bios.begin() + static_cast<std::ptrdiff_t>(groupLastPage + 0x100));
  for (std::size_t vector = 0; vector < 3; ++vector) {
    bios[groupLastPage + 0xFFA + vector * 2] = 0x00;
    bios[groupLastPage + 0xFFA + vector * 2 + 1] = 0xF1;
  }
  return bios;
}

std::vector<std::uint32_t> pixelsOf(const BungMachine& machine) {
  const hw::FrameBuffer frame = machine.frame();
  return {frame.pixels.begin(), frame.pixels.end()};
}

std::vector<float> drainAudio(BungMachine& machine) {
  std::vector<float> samples;
  machine.takeAudio(samples);
  return samples;
}

/** 装好盘片、按着一个键、动过鼠标并通电的主机。 */
struct Rig {
  explicit Rig(std::vector<std::uint8_t> bios) : drive(std::make_shared<StandardFloppyDrive>()), machine(std::move(bios), nullptr, drive) {
    drive->insertImage(std::vector<std::uint8_t>(1474560, 0), false, "games/a.img");
    machine.powerOn();
    const auto scanCode = ember::logic::hardware::KeyboardBung::scanCodeFor("KeyA");
    if (scanCode) machine.input(hw::KeyInput{"KeyA", true});
    hw::MouseInput mouse;
    mouse.dx = 5;
    mouse.dy = -3;
    mouse.buttons = 1;
    machine.input(mouse);
  }
  std::shared_ptr<StandardFloppyDrive> drive;
  BungMachine machine;
};

/** 存档后继续运行与读档后重新运行，状态、画面与声音必须完全相同。 */
void expectExactRestore(BungMachine& machine) {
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

TEST(BungMachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGave) {
  Rig rig(standardBios());
  expectExactRestore(rig.machine);
}

TEST(BungMachineState, TheKwBiosRestoresExactlyToo) {
  Rig rig(kwBios());
  expectExactRestore(rig.machine);
}

TEST(BungMachineState, RefusesWhilePoweredOffAndRejectsABrokenOrForeignSave) {
  BungMachine machine(standardBios());
  EXPECT_TRUE(machine.supportsState());
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(machine.saveState()); }), std::string(hw::ERROR_STATE_UNSUPPORTED));

  machine.powerOn();
  machine.runFrame();
  const std::vector<std::uint8_t> saved = machine.saveState();
  const std::vector<std::uint8_t> truncated(saved.begin(), saved.begin() + static_cast<std::ptrdiff_t>(saved.size() / 2));
  EXPECT_EQ(errorCodeOf([&] { machine.loadState(truncated); }), std::string(hw::ERROR_STATE_CORRUPT));

  BungMachine kw(kwBios());
  kw.powerOn();
  EXPECT_EQ(errorCodeOf([&] { kw.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT)) << "邦谷博士 PC Jr. 的存档不能读进 KW";
}

TEST(BungMachineState, TheDiskInTheDriveMustBeTheOneThatWasThereWhenSaving) {
  Rig rig(standardBios());
  rig.machine.runFrame();
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  // 程序在存档之后写了盘：还是同一张盘，可以读档
  rig.drive->writeByte(100, 0x42);
  EXPECT_NO_THROW(rig.machine.loadState(saved));

  // 换了一张盘（来源不同）、取出了盘片：拒绝
  rig.drive->insertImage(std::vector<std::uint8_t>(1474560, 0), false, "games/b.img");
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
  rig.drive->ejectImage();
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
}

}  // namespace
