/*
 * ------------------------------------------------------------------------
 * 名称：apple-state-test.cpp
 * 说明：苹果 II、苹果 IIe 与中华学习机的整机存档与读档测试：
 *       存档后继续运行与读档后重新运行得到完全相同的
 *       状态、画面与声音，读档后立即再存字节相同，
 *       换了盘片或没有通电的存档被拒绝，装了 Z80 卡与汉卡也能存档与读档。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：用手写的小程序当 ROM（复位向量指向 $D000）：
 *       主循环让 $10、$11 组成的计数一直增加，翻转扬声器，
 *       切换图形与文本显示，把计数写进文本页与高分辨率页；存档点选在一帧中间。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "bootstrap/machines/apple2/apple2.hpp"
#include "bootstrap/machines/apple2e/apple2e.hpp"
#include "bootstrap/machines/cec/cec.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "fc-test-support.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::Apple2eBoard;
using ember::bootstrap::Apple2eMachine;
using ember::bootstrap::Apple2eVariant;
using ember::bootstrap::Apple2Board;
using ember::bootstrap::Apple2Machine;
using ember::bootstrap::Apple2Variant;
using ember::bootstrap::CecBoard;
using ember::bootstrap::CecMachine;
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

/** 有动静的主循环程序，放在 $D000。 */
std::vector<std::uint8_t> busyProgram() {
  Assembler main(0xD000);
  main.ldaAbs(0xC050);  // 图形
  main.ldaAbs(0xC057);  // 高分辨率
  const std::uint16_t loop = main.here();
  main.incAbs(0x10).bne(loop).incAbs(0x11);
  main.ldaAbs(0xC030);  // 翻转扬声器
  main.ldaAbs(0x11).staAbs(0x0400).staAbs(0x2000);
  main.incAbs(0x12).ldaAbs(0x12).staAbs(0x2001);
  main.ldaAbs(0xC000);  // 读键盘
  main.jmp(loop);
  return main.bytes();
}

/** 画面的像素拷贝。 */
template <typename Machine>
std::vector<std::uint32_t> pixelsOf(const Machine& machine) {
  const hw::FrameBuffer frame = machine.frame();
  return {frame.pixels.begin(), frame.pixels.end()};
}

/** 取走并返回声音的采样。 */
template <typename Machine>
std::vector<float> drainAudio(Machine& machine) {
  std::vector<float> samples;
  machine.takeAudio(samples);
  return samples;
}

/** 存档后继续运行与读档后重新运行，状态、画面与声音必须完全相同。 */
template <typename Machine>
void expectExactRestore(Machine& machine) {
  machine.powerOn();
  machine.run(14 * 17030 * 2 + 14 * 4321);
  drainAudio(machine);
  const std::vector<std::uint8_t> saved = machine.saveState();

  machine.run(14 * 17030 * 5);
  const std::vector<std::uint8_t> expectedState = machine.saveState();
  const std::vector<std::uint32_t> expectedPixels = pixelsOf(machine);
  const std::vector<float> expectedAudio = drainAudio(machine);
  ASSERT_NE(expectedState, saved) << "又运行了 5 帧，状态应当变了";
  ASSERT_FALSE(expectedAudio.empty());

  machine.loadState(saved);
  EXPECT_EQ(machine.saveState(), saved) << "读档后立即再存，字节应当相同";
  drainAudio(machine);
  machine.run(14 * 17030 * 5);
  EXPECT_EQ(machine.saveState(), expectedState);
  EXPECT_EQ(pixelsOf(machine), expectedPixels);
  EXPECT_EQ(drainAudio(machine), expectedAudio);
}

std::vector<std::uint8_t> apple2Rom() {
  std::vector<std::uint8_t> rom(Apple2Board::ROM_SIZE);
  const auto program = busyProgram();
  std::copy(program.begin(), program.end(), rom.begin());
  rom[0x2FFC] = 0x00;
  rom[0x2FFD] = 0xD0;
  return rom;
}

std::vector<std::uint8_t> apple2eRom() {
  std::vector<std::uint8_t> rom(Apple2eBoard::ROM_SIZE);
  const auto program = busyProgram();
  std::copy(program.begin(), program.end(), rom.begin() + 0x1000);
  rom[0x3FFC] = 0x00;
  rom[0x3FFD] = 0xD0;
  return rom;
}

/** 中华学习机：$C000 以上在内部 ROM 的 $4000 起。 */
std::vector<std::uint8_t> cecRom() {
  std::vector<std::uint8_t> rom(CecBoard::ROM_SIZE);
  const auto program = busyProgram();
  std::copy(program.begin(), program.end(), rom.begin() + 0x5000);
  rom[0x7FFC] = 0x00;
  rom[0x7FFD] = 0xD0;
  return rom;
}

TEST(Apple2MachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGave) {
  Apple2Machine plus(Apple2Variant::plus(), apple2Rom());
  expectExactRestore(plus);
  Apple2Machine original(Apple2Variant::original(), apple2Rom());
  expectExactRestore(original);
}

TEST(Apple2eMachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGave) {
  Apple2eMachine standard(Apple2eVariant::standard(), apple2eRom());
  expectExactRestore(standard);
  Apple2eMachine enhanced(Apple2eVariant::enhanced(), apple2eRom());
  expectExactRestore(enhanced);
}

TEST(CecMachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGave) {
  for (const auto model : {ember::bootstrap::CecModel::CecI, ember::bootstrap::CecModel::Cec2000}) {
    CecMachine machine(cecRom(), nullptr, nullptr, nullptr, nullptr, false, false, nullptr, model);
    expectExactRestore(machine);
  }
}

TEST(Apple2MachineState, ASaveFromAnotherMachineOrAWrongBoardIsRejected) {
  Apple2Machine plus(Apple2Variant::plus(), apple2Rom());
  plus.powerOn();
  plus.run(14 * 1000);
  const std::vector<std::uint8_t> saved = plus.saveState();

  Apple2Machine original(Apple2Variant::original(), apple2Rom());
  original.powerOn();
  EXPECT_EQ(errorCodeOf([&] { original.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));

  Apple2eMachine apple2e(Apple2eVariant::standard(), apple2eRom());
  apple2e.powerOn();
  EXPECT_EQ(errorCodeOf([&] { apple2e.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));

  std::vector<std::uint8_t> truncated(saved.begin(), saved.begin() + static_cast<std::ptrdiff_t>(saved.size() / 2));
  EXPECT_EQ(errorCodeOf([&] { plus.loadState(truncated); }), std::string(hw::ERROR_STATE_CORRUPT));
}

/** 读键盘的程序：不停地把 $C000 的值存进 $0300，再清按键标志。 */
std::vector<std::uint8_t> keyReaderRom() {
  Assembler main(0xD000);
  const std::uint16_t loop = main.here();
  main.ldaAbs(0xC000).staAbs(0x0300).ldaAbs(0xC010).jmp(loop);
  std::vector<std::uint8_t> rom(Apple2Board::ROM_SIZE);
  std::copy(main.bytes().begin(), main.bytes().end(), rom.begin());
  rom[0x2FFC] = 0x00;
  rom[0x2FFD] = 0xD0;
  return rom;
}

TEST(Apple2MachineState, KeysHeldWhenSavingStayInTheSaveUntilTheRuntimeReleasesThem) {
  Apple2Machine machine(Apple2Variant::plus(), keyReaderRom());
  const auto lastKey = [&machine] {
    std::uint8_t value = 0;
    machine.debugger()->readMemory("cpu", 0x0300, std::span<std::uint8_t>(&value, 1));
    return static_cast<std::uint8_t>(value & 0x7F);
  };
  machine.powerOn();
  machine.input(hw::KeyInput{"ControlLeft", true});
  machine.run(14 * 17030);
  const std::vector<std::uint8_t> saved = machine.saveState();

  // 存档之后 Ctrl 已经松开，读档又把存档时按着的 Ctrl 带了回来
  machine.input(hw::KeyInput{"ControlLeft", false});
  machine.loadState(saved);
  machine.input(hw::KeyInput{"KeyA", true});
  machine.run(14 * 17030);
  EXPECT_EQ(lastKey(), 0x01) << "读档后 Ctrl 还按着，A 变成控制码";

  // 运行服务读档后松开存档里的键，再按回用户现在按着的
  machine.input(hw::KeyInput{"KeyA", false});
  machine.loadState(saved);
  machine.releaseKeys();
  machine.input(hw::KeyInput{"KeyA", true});
  machine.run(14 * 17030);
  EXPECT_EQ(lastKey(), 0x41);
}

TEST(Apple2MachineState, RefusesWhilePoweredOff) {
  Apple2Machine machine(Apple2Variant::plus(), apple2Rom());
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(machine.saveState()); }), std::string(hw::ERROR_STATE_UNSUPPORTED));
  EXPECT_TRUE(machine.supportsState());
}

/**
 * 第一条指令把 Z80 程序写进 $1000（Z80 的 $0000），
 * 再写 $C400 让 Z80 接管；Z80 把 $0300（机器的 $1300）一直加一。
 */
std::vector<std::uint8_t> z80StarterRom() {
  const std::uint8_t z80Program[] = {0x21, 0x00, 0x03, 0x34, 0x18, 0xFD};
  Assembler main(0xD000);
  for (std::size_t index = 0; index < sizeof(z80Program); ++index) main.ldaImm(z80Program[index]).staAbs(static_cast<std::uint16_t>(0x1000 + index));
  main.ldaImm(0).staAbs(0xC400);
  main.jmpSelf();
  std::vector<std::uint8_t> rom(Apple2Board::ROM_SIZE);
  std::copy(main.bytes().begin(), main.bytes().end(), rom.begin());
  rom[0x2FFC] = 0x00;
  rom[0x2FFD] = 0xD0;
  return rom;
}

TEST(Apple2MachineState, TheZ80CardAndTheHanziCardComeBackWithTheirState) {
  Apple2Machine machine(Apple2Variant::plus(), z80StarterRom(), nullptr, nullptr, nullptr, nullptr, true, true);
  EXPECT_TRUE(machine.supportsState());
  machine.powerOn();
  machine.run(14 * 17030 * 2 + 14 * 4321);
  const std::vector<std::uint8_t> hanziEdit{0xAB, 0xCD};
  machine.debugger()->writeMemory("board.ramCard", 0x100, hanziEdit);
  const std::vector<std::uint8_t> saved = machine.saveState();

  machine.run(14 * 17030 * 3);
  const std::vector<std::uint8_t> expectedState = machine.saveState();
  ASSERT_NE(expectedState, saved) << "Z80 一直在跑，状态应当变了";
  machine.debugger()->writeMemory("board.ramCard", 0x100, std::vector<std::uint8_t>{0x00, 0x00});

  machine.loadState(saved);
  EXPECT_EQ(machine.saveState(), saved) << "读档后立即再存，字节应当相同";
  std::vector<std::uint8_t> hanzi(2);
  machine.debugger()->readMemory("board.ramCard", 0x100, hanzi);
  EXPECT_EQ(hanzi, hanziEdit) << "汉卡的内容要读回来";
  machine.run(14 * 17030 * 3);
  EXPECT_EQ(machine.saveState(), expectedState) << "Z80 从存档的那一刻继续跑，结果必须与不读档时一致";
}

TEST(Apple2MachineState, ASaveWithCardsIsRefusedByAMachineWithADifferentSetOfCards) {
  Apple2Machine withCards(Apple2Variant::plus(), z80StarterRom(), nullptr, nullptr, nullptr, nullptr, true, true);
  withCards.powerOn();
  withCards.run(14 * 17030);
  const std::vector<std::uint8_t> saved = withCards.saveState();

  Apple2Machine withoutCards(Apple2Variant::plus(), z80StarterRom());
  withoutCards.powerOn();
  EXPECT_EQ(errorCodeOf([&] { withoutCards.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
  Apple2Machine onlyHanzi(Apple2Variant::plus(), z80StarterRom(), nullptr, nullptr, nullptr, nullptr, false, true);
  onlyHanzi.powerOn();
  EXPECT_EQ(errorCodeOf([&] { onlyHanzi.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));

  const std::vector<std::uint8_t> plain = withoutCards.saveState();
  EXPECT_EQ(errorCodeOf([&] { withCards.loadState(plain); }), std::string(hw::ERROR_STATE_CORRUPT));
}

TEST(Apple2eMachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGaveWithTheCardsInstalled) {
  Apple2eMachine machine(Apple2eVariant::enhanced(), apple2eRom(), nullptr, nullptr, nullptr, nullptr, true, true);
  expectExactRestore(machine);
}

TEST(CecMachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGaveWithTheCardsInstalled) {
  CecMachine machine(cecRom(), nullptr, nullptr, nullptr, nullptr, true, true, nullptr, ember::bootstrap::CecModel::CecI);
  EXPECT_TRUE(machine.supportsState());
  expectExactRestore(machine);
}

TEST(Apple2MachineState, TheDiskInTheDriveMustBeTheOneThatWasThereWhenSaving) {
  auto driveA = std::make_shared<StandardFloppyDrive>();
  Apple2Machine machine(Apple2Variant::plus(), apple2Rom(), nullptr, nullptr, driveA);
  driveA->insertImage(std::vector<std::uint8_t>(143360, 0), false, "games/a.dsk");
  machine.powerOn();
  machine.run(14 * 17030);
  const std::vector<std::uint8_t> saved = machine.saveState();

  // 程序在存档之后写了盘：还是同一张盘，可以读档
  driveA->writeByte(100, 0x42);
  EXPECT_NO_THROW(machine.loadState(saved));

  // 换了一张盘（来源不同）、取出了盘片：拒绝
  driveA->insertImage(std::vector<std::uint8_t>(143360, 0), false, "games/b.dsk");
  EXPECT_EQ(errorCodeOf([&] { machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
  driveA->ejectImage();
  EXPECT_EQ(errorCodeOf([&] { machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
}

}  // namespace
