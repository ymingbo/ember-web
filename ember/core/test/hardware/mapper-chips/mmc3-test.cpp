/*
 * ------------------------------------------------------------------------
 * 名称：mmc3-test.cpp
 * 说明：MMC3 芯片的测试：程序页与图案页的页号（含选择位的模式与反转）、名称表镜像位、A12 边沿的 IRQ 计数（滤波、重载、允许与撤销）、上电复位，以及经 MapperCircuit 契约使用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-16
 * 备注：芯片只给页号，页号落到哪块存储由使用它的板子决定，板子的换算在使用它的主机型号的测试里（如 sb2000-fc-mode-test.cpp）。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "contracts/hardware/state-stream.hpp"
#include "logic/hardware/lines/wired-or-line.hpp"
#include "logic/hardware/mapper-chips/mmc3/mmc3.hpp"

namespace {

using ember::contracts::hardware::BankSpace;
using ember::contracts::hardware::CircuitMirroring;
using ember::contracts::hardware::MapperCircuit;
using ember::contracts::hardware::StateReader;
using ember::contracts::hardware::StateWriter;
using ember::logic::hardware::WiredOrIrqLine;
using ember::logic::hardware::mapper_chips::Mmc3;

/** 芯片测试台。 */
struct Rig {
  Rig() : chip(irq) {}

  /** 写页寄存器 R0-R7，保持选择位。 */
  void setRegister(unsigned index, std::uint8_t value) {
    chip.writeRegister(0x8000, static_cast<std::uint8_t>((chip.selector() & 0xC0U) | index));
    chip.writeRegister(0x8001, value);
  }

  /** 设置 $8000 的选择位（位 7 反转图案、位 6 程序模式），选中的寄存器号为 0。 */
  void setSelectorBits(std::uint8_t bits) { chip.writeRegister(0x8000, bits); }

  /** 一次 A12 上升沿：先有足够多的低电平访问，再变高。 */
  void clockEdge() {
    for (unsigned i = 0; i < Mmc3::A12_LOW_ACCESSES; ++i) chip.onVideoAddress(0x0000);
    chip.onVideoAddress(0x1000);
  }

  WiredOrIrqLine irq;
  Mmc3 chip;
};

TEST(Mmc3, ProgramBanksFollowTheRegistersAndTheModeBit) {
  Rig rig;
  // 上电值：R6、R7 为 0，$C000 与 $E000 固定为倒数第 2 页与最后一页（页号线全为高）。
  EXPECT_EQ(rig.chip.programBank(0x8000), 0U);
  EXPECT_EQ(rig.chip.programBank(0xA000), 0U);
  EXPECT_EQ(rig.chip.programBank(0xC000), Mmc3::SECOND_LAST_PROGRAM_BANK);
  EXPECT_EQ(rig.chip.programBank(0xE000), Mmc3::LAST_PROGRAM_BANK);
  EXPECT_EQ(rig.chip.programBank(0xFFFC), Mmc3::LAST_PROGRAM_BANK);

  rig.setRegister(6, 5);
  rig.setRegister(7, 9);
  EXPECT_EQ(rig.chip.programBank(0x8123), 5U);
  EXPECT_EQ(rig.chip.programBank(0xA000), 9U);
  EXPECT_EQ(rig.chip.programBank(0xC000), Mmc3::SECOND_LAST_PROGRAM_BANK);

  // 选择位 6：$8000 固定为倒数第 2 页，$C000 由 R6 选。
  rig.setSelectorBits(0x40);
  EXPECT_EQ(rig.chip.programBank(0x8000), Mmc3::SECOND_LAST_PROGRAM_BANK);
  EXPECT_EQ(rig.chip.programBank(0xC000), 5U);
  EXPECT_EQ(rig.chip.programBank(0xE000), Mmc3::LAST_PROGRAM_BANK);

  // 程序页号是 6 位。
  rig.setSelectorBits(0x00);
  rig.setRegister(6, 0xFF);
  EXPECT_EQ(rig.chip.programBank(0x8000), 0x3FU);
}

TEST(Mmc3, CharacterBanksFollowTheRegistersAndTheInversionBit) {
  Rig rig;
  rig.setRegister(0, 4);
  rig.setRegister(1, 10);
  rig.setRegister(2, 21);
  rig.setRegister(3, 22);
  rig.setRegister(4, 23);
  rig.setRegister(5, 24);
  // 不反转：$0000-$07FF 是 R0 的 2K，$0800-$0FFF 是 R1 的 2K，$1000-$1FFF 是 R2-R5 的 1K。
  EXPECT_EQ(rig.chip.characterBank(0x0000), 4U);
  EXPECT_EQ(rig.chip.characterBank(0x0400), 5U);
  EXPECT_EQ(rig.chip.characterBank(0x0800), 10U);
  EXPECT_EQ(rig.chip.characterBank(0x0C10), 11U);
  EXPECT_EQ(rig.chip.characterBank(0x1000), 21U);
  EXPECT_EQ(rig.chip.characterBank(0x1400), 22U);
  EXPECT_EQ(rig.chip.characterBank(0x1800), 23U);
  EXPECT_EQ(rig.chip.characterBank(0x1FFF), 24U);
  // 反转：两个半区对调。
  rig.setSelectorBits(0x80);
  EXPECT_EQ(rig.chip.characterBank(0x0000), 21U);
  EXPECT_EQ(rig.chip.characterBank(0x0C00), 24U);
  EXPECT_EQ(rig.chip.characterBank(0x1000), 4U);
  EXPECT_EQ(rig.chip.characterBank(0x1400), 5U);
  EXPECT_EQ(rig.chip.characterBank(0x1800), 10U);
  // R0、R1 取偶数页，R2-R5 取全部 8 位。
  rig.setSelectorBits(0x00);
  rig.setRegister(0, 0xFF);
  EXPECT_EQ(rig.chip.characterBank(0x0000), 0xFEU);
  EXPECT_EQ(rig.chip.characterBank(0x0400), 0xFFU);
  rig.setRegister(2, 0xFF);
  EXPECT_EQ(rig.chip.characterBank(0x1000), 0xFFU);
}

TEST(Mmc3, MirrorBitFollowsTheEvenAddressesOfTheMirrorRegister) {
  Rig rig;
  EXPECT_FALSE(rig.chip.horizontalMirroring()) << "上电后垂直镜像";
  rig.chip.writeRegister(0xA000, 1);
  EXPECT_TRUE(rig.chip.horizontalMirroring());
  rig.chip.writeRegister(0xA001, 0);  // PRG RAM 保护，忽略
  EXPECT_TRUE(rig.chip.horizontalMirroring());
  rig.chip.writeRegister(0xBFFE, 0);  // 偶地址都是镜像寄存器
  EXPECT_FALSE(rig.chip.horizontalMirroring());
}

TEST(Mmc3, IrqCountsA12RisesAndHoldsUntilAcknowledged) {
  Rig rig;
  rig.chip.writeRegister(0xC000, 2);  // 锁存值
  rig.chip.writeRegister(0xC001, 0);  // 下一次计数时重载
  rig.chip.writeRegister(0xE001, 0);  // 允许
  rig.clockEdge();                    // 装入 2
  EXPECT_EQ(rig.chip.irqCounter(), 2);
  EXPECT_FALSE(rig.irq.active());
  rig.clockEdge();  // 1
  EXPECT_FALSE(rig.irq.active());
  rig.clockEdge();  // 0：拉起 IRQ
  EXPECT_EQ(rig.chip.irqCounter(), 0);
  EXPECT_TRUE(rig.irq.active());
  rig.clockEdge();  // 计数器为 0 时重载，IRQ 仍然保持
  EXPECT_EQ(rig.chip.irqCounter(), 2);
  EXPECT_TRUE(rig.irq.active());
  rig.chip.writeRegister(0xE000, 0);  // 关闭并撤销
  EXPECT_FALSE(rig.irq.active());
  EXPECT_FALSE(rig.chip.irqEnabled());
  rig.clockEdge();
  rig.clockEdge();
  EXPECT_FALSE(rig.irq.active()) << "关闭后计数到 0 也不产生 IRQ";
}

TEST(Mmc3, ALatchOfZeroRaisesTheIrqOnEveryEdge) {
  Rig rig;
  rig.chip.writeRegister(0xC000, 0);
  rig.chip.writeRegister(0xE001, 0);
  rig.clockEdge();
  EXPECT_TRUE(rig.irq.active());
}

TEST(Mmc3, ShortLowPeriodsAndRepeatedHighAccessesDoNotClock) {
  Rig rig;
  rig.chip.writeRegister(0xC000, 5);
  rig.chip.writeRegister(0xC001, 0);
  rig.clockEdge();
  ASSERT_EQ(rig.chip.irqCounter(), 5);
  // 低电平只有 2 次访问（图块取名称与属性）：不计数。
  rig.chip.onVideoAddress(0x2000);
  rig.chip.onVideoAddress(0x23C0);
  rig.chip.onVideoAddress(0x1000);
  EXPECT_EQ(rig.chip.irqCounter(), 5);
  // 一直是高电平：不计数。
  for (int i = 0; i < 10; ++i) rig.chip.onVideoAddress(0x1FF0);
  EXPECT_EQ(rig.chip.irqCounter(), 5);
  // 名称表镜像区 $3000-$3EFF 的 A12 也是 1。
  for (unsigned i = 0; i < Mmc3::A12_LOW_ACCESSES; ++i) rig.chip.onVideoAddress(0x2000);
  rig.chip.onVideoAddress(0x3000);
  EXPECT_EQ(rig.chip.irqCounter(), 4);
}

TEST(Mmc3, RevAOnlyRaisesTheIrqWhenTheCounterWasRunningOrReloadedAndReachesZero) {
  WiredOrIrqLine irq;
  Mmc3 chip(irq, true);
  const auto clock = [&] {
    for (unsigned i = 0; i < Mmc3::A12_LOW_ACCESSES; ++i) chip.onVideoAddress(0x0000);
    chip.onVideoAddress(0x1000);
  };
  chip.writeRegister(0xC000, 0);
  chip.writeRegister(0xE001, 0);
  clock();  // 计数器为 0 且没有重载请求：装入 0，A 版不发 IRQ
  EXPECT_FALSE(irq.active());
  chip.writeRegister(0xC001, 0);
  clock();  // 有重载请求：装入 0 并发 IRQ
  EXPECT_TRUE(irq.active());
}

TEST(Mmc3, TheRamProtectRegisterIsKeptForTheBoardToUse) {
  Rig rig;
  rig.chip.writeRegister(0xA001, 0xC0);
  const auto fields = static_cast<MapperCircuit&>(rig.chip).state();
  EXPECT_EQ(fields.back().name, "ramProtect");
  EXPECT_EQ(fields.back().value, 0xC0U);
  rig.chip.reset();
  EXPECT_EQ(static_cast<MapperCircuit&>(rig.chip).state().back().value, 0x80U) << "上电时 PRG RAM 允许、可写";
}

TEST(Mmc3, DisablingTheIrqFromTheBoardClearsTheRequest) {
  Rig rig;
  rig.chip.writeRegister(0xC000, 0);
  rig.chip.writeRegister(0xE001, 0);
  rig.clockEdge();
  ASSERT_TRUE(rig.irq.active());
  rig.chip.disableIrq();
  EXPECT_FALSE(rig.irq.active());
  EXPECT_FALSE(rig.chip.irqEnabled());
}

TEST(Mmc3, ResetClearsEverything) {
  Rig rig;
  rig.setRegister(6, 7);
  rig.chip.writeRegister(0xA000, 1);
  rig.chip.writeRegister(0xC000, 9);
  rig.chip.writeRegister(0xE001, 0);
  rig.chip.reset();
  EXPECT_EQ(rig.chip.registerValue(6), 0);
  EXPECT_FALSE(rig.chip.horizontalMirroring());
  EXPECT_EQ(rig.chip.irqLatch(), 0);
  EXPECT_FALSE(rig.chip.irqEnabled());
}

TEST(Mmc3, WorksThroughTheMapperCircuitContract) {
  Rig rig;
  MapperCircuit& circuit = rig.chip;
  circuit.writeRegister(0x8000, 6);
  circuit.writeRegister(0x8001, 5);
  circuit.writeRegister(0x8000, 0);
  circuit.writeRegister(0x8001, 0x42);
  EXPECT_EQ(circuit.bankSize(BankSpace::Program, 0x8000), 8U * 1024);
  EXPECT_EQ(circuit.bankSize(BankSpace::Character, 0x0000), 1024U);
  EXPECT_EQ(circuit.bank(BankSpace::Program, 0x8000), 5U);
  EXPECT_EQ(circuit.bank(BankSpace::Program, 0xE000), Mmc3::LAST_PROGRAM_BANK);
  EXPECT_EQ(circuit.bank(BankSpace::Character, 0x0000), 0x42U);
  EXPECT_EQ(circuit.bank(BankSpace::Character, 0x0400), 0x43U);
  EXPECT_FALSE(circuit.readRegister(0x8000).has_value()) << "MMC3 的寄存器不驱动数据线";
  EXPECT_EQ(circuit.mirroring(), CircuitMirroring::Vertical);
  circuit.writeRegister(0xA000, 1);
  EXPECT_EQ(circuit.mirroring(), CircuitMirroring::Horizontal);
}

TEST(Mmc3, StateListsTheRegistersInAStableOrder) {
  Rig rig;
  rig.setRegister(6, 7);
  rig.chip.writeRegister(0xC000, 9);
  const auto fields = static_cast<MapperCircuit&>(rig.chip).state();
  ASSERT_EQ(fields.size(), 14U);
  EXPECT_EQ(fields[0].name, "selector");
  EXPECT_EQ(fields[7].name, "r6");
  EXPECT_EQ(fields[7].value, 7U);
  EXPECT_EQ(fields[10].name, "irqLatch");
  EXPECT_EQ(fields[10].value, 9U);
  EXPECT_EQ(fields[12].name, "irqEnabled");
  EXPECT_EQ(fields[13].name, "ramProtect");
  for (const auto& field : fields) EXPECT_FALSE(field.description.empty()) << field.name;
}

TEST(Mmc3, TheCircuitContractSavesAndRestoresTheRegistersAndTheRunningCounter) {
  Rig saver;
  saver.setRegister(6, 7);
  saver.chip.writeRegister(0xA000, 1);
  saver.chip.writeRegister(0xA001, 0xC0);
  saver.chip.writeRegister(0xC000, 5);
  saver.chip.writeRegister(0xC001, 0);
  saver.chip.writeRegister(0xE001, 0);
  saver.clockEdge();
  saver.clockEdge();
  StateWriter out;
  static_cast<const MapperCircuit&>(saver.chip).saveState(out);

  Rig loader;
  StateReader in(out.data());
  static_cast<MapperCircuit&>(loader.chip).loadState(in);
  EXPECT_NO_THROW(in.finish());
  const auto expected = static_cast<MapperCircuit&>(saver.chip).state();
  const auto restored = static_cast<MapperCircuit&>(loader.chip).state();
  ASSERT_EQ(restored.size(), expected.size());
  for (std::size_t index = 0; index < expected.size(); ++index) EXPECT_EQ(restored[index].value, expected[index].value) << expected[index].name;
  for (unsigned edge = 0; edge < 5; ++edge) {
    saver.clockEdge();
    loader.clockEdge();
    EXPECT_EQ(loader.chip.irqCounter(), saver.chip.irqCounter());
  }
}

}  // namespace
