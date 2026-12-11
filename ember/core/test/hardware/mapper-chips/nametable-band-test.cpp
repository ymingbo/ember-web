/*
 * ------------------------------------------------------------------------
 * 名称：nametable-band-test.cpp
 * 说明：分带显示电路的测试：关闭时图案表 1 用第 1 页，
 *       打开后页号随最近一次名称表地址所在的带变化，属性字节不改变带号，带号变化时才报告页号变化。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：页大小 4K；页号单位与页大小一致。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "contracts/hardware/state-stream.hpp"
#include "logic/hardware/mapper-chips/nametable-band/nametable-band.hpp"

namespace {

using ember::contracts::hardware::BankSpace;
using ember::contracts::hardware::StateReader;
using ember::contracts::hardware::StateWriter;
using ember::logic::hardware::mapper_chips::NametableBand;

TEST(NametableBand, PageIsOneWhileBandingIsOff) {
  NametableBand chip;
  chip.reset();
  EXPECT_EQ(chip.bankSize(BankSpace::Character, 0), 4096U);
  EXPECT_EQ(chip.bank(BankSpace::Character, 0), 1U);
  chip.onVideoAddress(0x2300);
  EXPECT_EQ(chip.bank(BankSpace::Character, 0), 1U);
  EXPECT_FALSE(chip.takeBankChange());
}

TEST(NametableBand, PageFollowsTheBandOfTheLastNametableAddressOnceBandingIsOn) {
  NametableBand chip;
  chip.reset();
  chip.writeRegister(0, 1);
  chip.onVideoAddress(0x2300);
  EXPECT_TRUE(chip.takeBankChange());
  EXPECT_EQ(chip.bank(BankSpace::Character, 0), 7U);
  EXPECT_FALSE(chip.takeBankChange());
  chip.onVideoAddress(0x2400);
  EXPECT_TRUE(chip.takeBankChange());
  EXPECT_EQ(chip.bank(BankSpace::Character, 0), 1U);
}

TEST(NametableBand, AttributeBytesAndPatternAddressesDoNotChangeTheBand) {
  NametableBand chip;
  chip.reset();
  chip.writeRegister(0, 1);
  chip.onVideoAddress(0x2100);
  ASSERT_TRUE(chip.takeBankChange());
  chip.onVideoAddress(0x23C0);
  chip.onVideoAddress(0x1234);
  EXPECT_FALSE(chip.takeBankChange());
  EXPECT_EQ(chip.bank(BankSpace::Character, 0), 3U);
}

TEST(NametableBand, SwitchingBandingOffGivesPageOneAgain) {
  NametableBand chip;
  chip.reset();
  chip.writeRegister(0, 1);
  chip.onVideoAddress(0x2200);
  chip.writeRegister(0, 0);
  EXPECT_EQ(chip.bank(BankSpace::Character, 0), 1U);
}

TEST(NametableBand, SavedBandingTheBandAndThePendingChangeComeBack) {
  NametableBand saver;
  saver.reset();
  saver.writeRegister(0, 1);
  saver.onVideoAddress(0x2300);
  StateWriter out;
  saver.saveState(out);

  NametableBand loader;
  loader.reset();
  StateReader in(out.data());
  loader.loadState(in);
  EXPECT_NO_THROW(in.finish());
  EXPECT_EQ(loader.bank(BankSpace::Character, 0), 7U);
  EXPECT_TRUE(loader.takeBankChange()) << "带号变化还没有被取走时，读档后仍然要报告";
}

TEST(NametableBand, ABandNumberOutOfRangeIsRefused) {
  StateWriter out;
  out.section(ember::contracts::hardware::stateTag("NTBD"));
  out.boolean(true);
  out.u8(4);
  out.boolean(false);
  NametableBand chip;
  StateReader in(out.data());
  EXPECT_THROW(chip.loadState(in), ember::shared::CoreError);
}

}  /* namespace */
