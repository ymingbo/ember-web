/*
 * ------------------------------------------------------------------------
 * 名称：mmc1-test.cpp
 * 说明：MMC1 芯片的测试：串行写入攒满 5 位提交、位 7 复位、
 *       相邻 CPU 周期的重复写入只认第一次、控制寄存器各模式下的程序页与图案页、固定页、镜像位。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：芯片只给页号；页号落到哪块存储由使用它的板子决定。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "logic/hardware/mapper-chips/mmc1/mmc1.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "shared/errors/core-error.hpp"

namespace {

using ember::contracts::hardware::BankSpace;
using ember::contracts::hardware::CircuitMirroring;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::mapper_chips::Mmc1;

constexpr ember::contracts::hardware::MasterTime CYCLE = 15;

/** 测试台：每次写入之间隔 4 个 CPU 周期，不触发“相邻周期”的忽略。 */
struct Rig {
  Rig() : chip(scheduler, CYCLE) { chip.reset(); }

  /** 把 5 位的值串行写进 address 所在的寄存器。 */
  void load(std::uint16_t address, std::uint8_t value) {
    for (unsigned bit = 0; bit < 5; ++bit) {
      scheduler.advance(4 * CYCLE);
      chip.writeRegister(address, static_cast<std::uint8_t>((value >> bit) & 1U));
    }
  }

  MasterScheduler scheduler;
  Mmc1 chip;
};

TEST(Mmc1, PowerOnIsSixteenKilobyteModeWithTheLastPageFixedAtC000) {
  Rig rig;
  EXPECT_EQ(rig.chip.bankSize(BankSpace::Program, 0x8000), 16384U);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 0U);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0xC000), 15U);
}

TEST(Mmc1, TheFixedLastPageIsTheOneTheBoardGives) {
  Rig rig;
  rig.chip.setLastProgramBank(31);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0xC000), 31U);
  rig.load(0xE000, 0x05);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 5U);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0xC000), 31U);
}

TEST(Mmc1, TheFifthSerialWriteCommitsToTheRegisterChosenByTheAddress) {
  Rig rig;
  rig.load(0xE000, 0x05);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 5U);
  rig.load(0x8000, 0x02);
  EXPECT_EQ(rig.chip.mirroring(), CircuitMirroring::Vertical);
  EXPECT_EQ(rig.chip.bankSize(BankSpace::Program, 0x8000), 32768U) << "控制寄存器位 3 为 0：32K 模式";
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 2U) << "32K 模式里页号单位是 32K，取程序页寄存器的高 4 位";
}

TEST(Mmc1, WritingBitSevenClearsTheShiftRegisterAndForcesTheFixedLastPageMode) {
  Rig rig;
  rig.load(0x8000, 0x00);
  EXPECT_EQ(rig.chip.bankSize(BankSpace::Program, 0x8000), 32768U);
  rig.scheduler.advance(4 * CYCLE);
  rig.chip.writeRegister(0x8000, 0x01);
  rig.scheduler.advance(4 * CYCLE);
  rig.chip.writeRegister(0x8000, 0x80);
  EXPECT_EQ(rig.chip.bankSize(BankSpace::Program, 0x8000), 16384U);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0xC000), 15U);
  // 移位寄存器已经清空：再写满 5 位才提交。
  rig.load(0xE000, 0x03);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 3U);
}

TEST(Mmc1, AWriteOnTheNextCpuCycleIsIgnored) {
  Rig rig;
  rig.scheduler.advance(10 * CYCLE);
  rig.chip.writeRegister(0xE000, 1);
  rig.scheduler.advance(CYCLE);
  rig.chip.writeRegister(0xE000, 1);
  for (unsigned index = 0; index < 3; ++index) {
    rig.scheduler.advance(5 * CYCLE);
    rig.chip.writeRegister(0xE000, 1);
  }
  // 第二次写入被忽略时，只收到 4 位，还没有提交。
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 0U);
  rig.scheduler.advance(5 * CYCLE);
  rig.chip.writeRegister(0xE000, 1);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 0x1FU) << "5 位都是页号";
}

TEST(Mmc1, ProgramModesPickTheFixedAndTheSwitchedHalf) {
  Rig rig;
  rig.load(0xE000, 0x06);
  rig.load(0x8000, 0x08);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 0U) << "模式 2：$8000 固定第一页";
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0xC000), 6U);
  rig.load(0x8000, 0x0C);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 6U) << "模式 3：$C000 固定最后一页";
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0xC000), 15U);
  rig.load(0x8000, 0x00);
  EXPECT_EQ(rig.chip.bank(BankSpace::Program, 0x8000), 3U);
}

TEST(Mmc1, CharacterPagesAreOneKilobyteAndFollowTheEightOrFourKilobyteMode) {
  Rig rig;
  rig.load(0xA000, 0x05);
  rig.load(0xC000, 0x09);
  EXPECT_EQ(rig.chip.bankSize(BankSpace::Character, 0), 1024U);
  // 8K 模式：只看图案页 0 的位 4-1，一整个 8K。
  EXPECT_EQ(rig.chip.bank(BankSpace::Character, 0x0000), 2U * 8U);
  EXPECT_EQ(rig.chip.bank(BankSpace::Character, 0x1C00), 2U * 8U + 7U);
  // 4K 模式：两个 4K 各取自己的寄存器。
  rig.load(0x8000, 0x1C);
  EXPECT_EQ(rig.chip.bank(BankSpace::Character, 0x0400), 5U * 4U + 1U);
  EXPECT_EQ(rig.chip.bank(BankSpace::Character, 0x1000), 9U * 4U);
  EXPECT_EQ(rig.chip.bank(BankSpace::Character, 0x1800), 9U * 4U + 2U);
}

TEST(Mmc1, MirroringFollowsTheLowTwoBitsOfTheControlRegister) {
  Rig rig;
  const CircuitMirroring expected[] = {CircuitMirroring::Single0, CircuitMirroring::Single1, CircuitMirroring::Vertical, CircuitMirroring::Horizontal};
  for (unsigned value = 0; value < 4; ++value) {
    rig.load(0x8000, static_cast<std::uint8_t>(0x0C | value));
    EXPECT_EQ(rig.chip.mirroring(), expected[value]);
  }
}

TEST(Mmc1, RejectsACycleLengthThatIsNotPositive) {
  MasterScheduler scheduler;
  EXPECT_THROW(Mmc1(scheduler, 0), ember::shared::CoreError);
}

}  // namespace
