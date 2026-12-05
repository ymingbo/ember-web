/*
 * ------------------------------------------------------------------------
 * 名称：cpu-z80-test.cpp
 * 说明：Z80 CPU 核的测试：复位、各指令组的标志规则（含未文档化的位 3、位 5）、
 *       IX/IY 前缀、块指令、T 状态时序、HALT 与让出条件。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：全指令集的穷举校验由 zexall 完成，见 zexall-test.cpp。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <initializer_list>

#include "logic/hardware/cpu-z80/cpu-z80.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::logic::hardware::CpuZ80;

constexpr std::uint8_t F_C = 0x01;
constexpr std::uint8_t F_N = 0x02;
constexpr std::uint8_t F_P = 0x04;
constexpr std::uint8_t F_X = 0x08;
constexpr std::uint8_t F_H = 0x10;
constexpr std::uint8_t F_Y = 0x20;
constexpr std::uint8_t F_Z = 0x40;
constexpr std::uint8_t F_S = 0x80;

/** 64KB 内存的假总线：只累计 T 状态，不换算主时钟。 */
class Z80Rig {
 public:
  std::array<std::uint8_t, 0x10000> mem{};
  std::uint64_t tstates{0};

  Z80Rig() : cpu(bus_) {
    bus_.rig = this;
    cpu.reset();
  }

  void load(std::uint16_t address, std::initializer_list<std::uint8_t> bytes) {
    std::uint16_t at = address;
    for (const auto byte : bytes) mem[at++] = byte;
  }

  void startAt(std::uint16_t address) {
    auto regs = cpu.registers();
    regs.pc = address;
    cpu.setRegisters(regs);
  }

  std::uint32_t run(std::uint32_t budget = 1000) { return cpu.run(budget); }

  CpuZ80 cpu;

 private:
  class Bus final : public hw::Z80Bus {
   public:
    Z80Rig* rig{nullptr};
    std::uint8_t read(std::uint16_t address, unsigned tstates) override {
      rig->tstates += tstates;
      return rig->mem[address];
    }
    void write(std::uint16_t address, std::uint8_t value, unsigned tstates) override {
      rig->tstates += tstates;
      rig->mem[address] = value;
    }
    void idle(unsigned tstates) override { rig->tstates += tstates; }
  };

  Bus bus_;
};

// ---------------------------------------------------------------- 复位与基础

TEST(CpuZ80Reset, PowerOnClearsPcAndInterruptState) {
  Z80Rig rig;
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.pc, 0);
  EXPECT_EQ(regs.sp, 0xFFFF);
  EXPECT_EQ(regs.a, 0xFF);
  EXPECT_FALSE(regs.iff1);
  EXPECT_FALSE(regs.iff2);
  EXPECT_EQ(regs.im, 0);
  EXPECT_FALSE(regs.halted);
}

TEST(CpuZ80Ld, RegisterPairAndMemoryForms) {
  Z80Rig rig;
  rig.load(0x0000, {0x01, 0x34, 0x12, 0x21, 0x78, 0x56, 0x22, 0x00, 0x90, 0x3A, 0x00, 0x90});
  rig.run(40);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ((regs.b << 8) | regs.c, 0x1234);
  EXPECT_EQ((regs.h << 8) | regs.l, 0x5678);
  EXPECT_EQ(rig.mem[0x9000], 0x78);
  EXPECT_EQ(rig.mem[0x9001], 0x56);
  EXPECT_EQ(regs.a, 0x78);
}

TEST(CpuZ80Ld, IndexedMemoryUsesRealHDestination) {
  Z80Rig rig;
  // LD IX,$8000; LD H,(IX+5)：目标是真实 H，不是 IXH。
  rig.load(0x0000, {0xDD, 0x21, 0x00, 0x80, 0xDD, 0x66, 0x05});
  rig.mem[0x8005] = 0x42;
  rig.run(40);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.h, 0x42);
  EXPECT_EQ(regs.ix, 0x8000);
}

TEST(CpuZ80Ld, IndexedHalfRegisterForms) {
  Z80Rig rig;
  // LD IX,$1234; LD IXH,$AB：只改 IX 的高字节。
  rig.load(0x0000, {0xDD, 0x21, 0x34, 0x12, 0xDD, 0x26, 0xAB});
  rig.run(40);
  EXPECT_EQ(rig.cpu.registers().ix, 0xAB34);
}

// ---------------------------------------------------------------- 运算与标志

TEST(CpuZ80Alu, AddSetsHalfCarryOverflowAndUndocumentedBits) {
  Z80Rig rig;
  // LD A,$0F; ADD A,$01：半进位，结果 $10 的位 4 不在 F 里，位 3、位 5 为 0。
  rig.load(0x0000, {0x3E, 0x0F, 0xC6, 0x01});
  rig.run(20);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.a, 0x10);
  EXPECT_EQ(regs.f & (F_H | F_C | F_N), F_H);
  EXPECT_EQ(regs.f & (F_X | F_Y), 0x00);
}

TEST(CpuZ80Alu, CompareTakesUndocumentedBitsFromOperand) {
  Z80Rig rig;
  // LD A,$00; CP $28：结果 $D8，但位 3、位 5 取自操作数 $28。
  rig.load(0x0000, {0x3E, 0x00, 0xFE, 0x28});
  rig.run(20);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.a, 0x00);
  EXPECT_EQ(regs.f & (F_X | F_Y), 0x28);
  EXPECT_NE(regs.f & F_N, 0);
  EXPECT_NE(regs.f & F_C, 0);
}

TEST(CpuZ80Alu, IncKeepsCarryAndSetsOverflowAt80) {
  Z80Rig rig;
  // SCF; LD A,$7F; INC A：C 保留，$80 时 P 置位，半进位置位。
  rig.load(0x0000, {0x37, 0x3E, 0x7F, 0x3C});
  rig.run(30);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.a, 0x80);
  EXPECT_NE(regs.f & F_C, 0);
  EXPECT_NE(regs.f & F_P, 0);
  EXPECT_NE(regs.f & F_H, 0);
  EXPECT_NE(regs.f & F_S, 0);
}

TEST(CpuZ80Alu, DaaAfterAdditionAndSubtraction) {
  Z80Rig rig;
  // LD A,$15; ADD A,$27; DAA → $42；再 SUB $15; DAA → $27。
  rig.load(0x0000, {0x3E, 0x15, 0xC6, 0x27, 0x27, 0xD6, 0x15, 0x27});
  rig.run(60);
  EXPECT_EQ(rig.cpu.registers().a, 0x27);
}

TEST(CpuZ80Alu, ScfAndCcfUndocumentedBitsFromAOrPreviousFlags) {
  Z80Rig rig;
  // LD A,$28; LD HL 路径设 F 的位 3：用 LD A,$08; ADD A,$00 得 F3；SCF 后 F3/F5=(F|A)&28。
  rig.load(0x0000, {0x3E, 0x08, 0xC6, 0x00, 0x3E, 0x20, 0x37});
  rig.run(40);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.f & (F_X | F_Y), 0x28);
  EXPECT_NE(regs.f & F_C, 0);
  EXPECT_EQ(regs.f & (F_H | F_N), 0);
}

TEST(CpuZ80Rotate, RlcaOnlyTouchesCarryAndUndocumentedBits) {
  Z80Rig rig;
  // LD A,$85; RLCA：A=$0B，C=1，S/Z/P 保留（先前 ADD 置的 S 保留）。
  rig.load(0x0000, {0x3E, 0x85, 0x07});
  rig.run(20);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.a, 0x0B);
  EXPECT_NE(regs.f & F_C, 0);
  EXPECT_EQ(regs.f & (F_H | F_N), 0);
}

TEST(CpuZ80Cb, BitOnMemoryTakesUndocumentedBitsFromWzHigh) {
  Z80Rig rig;
  // LD HL,$2800; BIT 0,(HL)：WZ 高字节 $28 → F3/F5=$28。
  rig.load(0x0000, {0x21, 0x00, 0x28, 0xCB, 0x46});
  rig.mem[0x2800] = 0x01;
  rig.run(30);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.f & (F_X | F_Y), 0x28);
  EXPECT_EQ(regs.f & F_Z, 0);
  EXPECT_NE(regs.f & F_H, 0);
}

TEST(CpuZ80Cb, IndexedBitDoesNotWriteBackAndUsesAddressHigh) {
  Z80Rig rig;
  // LD IX,$3000; DD CB 05 46 = BIT 0,(IX+5)。
  rig.load(0x0000, {0xDD, 0x21, 0x00, 0x30, 0xDD, 0xCB, 0x05, 0x46});
  rig.mem[0x3005] = 0xFF;
  rig.run(40);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(rig.mem[0x3005], 0xFF);
  EXPECT_EQ(regs.f & (F_X | F_Y), 0x20);
  EXPECT_EQ(regs.f & F_Z, 0);
}

TEST(CpuZ80Cb, IndexedSetWritesBackAndCopiesToRegister) {
  Z80Rig rig;
  // LD IX,$3000; DD CB 00 C0 = SET 0,(IX+0),B：内存与 B 都置位。
  rig.load(0x0000, {0xDD, 0x21, 0x00, 0x30, 0xDD, 0xCB, 0x00, 0xC0});
  rig.mem[0x3000] = 0x00;
  rig.run(40);
  EXPECT_EQ(rig.mem[0x3000], 0x01);
  EXPECT_EQ(rig.cpu.registers().b, 0x01);
}

// ---------------------------------------------------------------- 交换与栈

TEST(CpuZ80Exchange, ExxSwapsShadowPairs) {
  Z80Rig rig;
  rig.load(0x0000, {0x01, 0x11, 0x11, 0xD9});
  rig.run(20);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ((regs.b << 8) | regs.c, 0xFFFF);
  EXPECT_EQ((regs.b2 << 8) | regs.c2, 0x1111);
}

TEST(CpuZ80Exchange, ExSpHlSwapsTopOfStack) {
  Z80Rig rig;
  // LD SP,$9000; LD HL,$1234; EX (SP),HL。
  rig.load(0x0000, {0x31, 0x00, 0x90, 0x21, 0x34, 0x12, 0xE3});
  rig.mem[0x9000] = 0xAA;
  rig.mem[0x9001] = 0xBB;
  rig.run(40);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ((regs.h << 8) | regs.l, 0xBBAA);
  EXPECT_EQ(rig.mem[0x9000], 0x34);
  EXPECT_EQ(rig.mem[0x9001], 0x12);
}

TEST(CpuZ80Stack, PushPopRoundTrip) {
  Z80Rig rig;
  rig.load(0x0000, {0x31, 0x00, 0x90, 0x01, 0x34, 0x12, 0xC5, 0xD1});
  rig.run(50);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ((regs.d << 8) | regs.e, 0x1234);
  EXPECT_EQ(regs.sp, 0x9000);
}

// ---------------------------------------------------------------- 控制流

TEST(CpuZ80Branch, DjnzCountsDownAndTiming) {
  Z80Rig rig;
  // LD B,$02; DJNZ -2（回到自身）：两次跳转后落到下一条。
  rig.load(0x0000, {0x06, 0x02, 0x10, 0xFE});
  const std::uint32_t used = rig.run(28);
  EXPECT_EQ(rig.cpu.registers().pc, 0x0004);
  EXPECT_EQ(rig.cpu.registers().b, 0);
  // LD B,n 7 + 13 + 8 = 28。
  EXPECT_EQ(used, 28u);
}

TEST(CpuZ80Call, CallPushesReturnAndRetRestores) {
  Z80Rig rig;
  rig.load(0x0000, {0x31, 0x00, 0x90, 0xCD, 0x00, 0x02});
  rig.load(0x0200, {0xC9});
  rig.run(37);
  EXPECT_EQ(rig.cpu.registers().pc, 0x0006);
  EXPECT_EQ(rig.cpu.registers().sp, 0x9000);
}

TEST(CpuZ80Halt, ConsumesBudgetUntilReset) {
  Z80Rig rig;
  rig.load(0x0000, {0x76});
  const std::uint32_t used = rig.run(100);
  EXPECT_EQ(used, 100u);
  EXPECT_TRUE(rig.cpu.registers().halted);
  rig.cpu.reset();
  EXPECT_FALSE(rig.cpu.registers().halted);
}

TEST(CpuZ80Yield, StopsBetweenInstructions) {
  Z80Rig rig;
  rig.load(0x0000, {0x00, 0x00, 0x00});
  int count = 0;
  rig.cpu.setYield([&] { return ++count > 2; });
  const std::uint32_t used = rig.run(100);
  EXPECT_EQ(used, 8u);
  EXPECT_EQ(rig.cpu.registers().pc, 0x0002);
}

// ---------------------------------------------------------------- ED 页

TEST(CpuZ80Ed, AdcHlFullFlags) {
  Z80Rig rig;
  // LD HL,$7FFF; LD BC,$0001; SCF; ADC HL,BC → $8001，S、P（溢出）置位。
  rig.load(0x0000, {0x21, 0xFF, 0x7F, 0x01, 0x01, 0x00, 0x37, 0xED, 0x4A});
  rig.run(60);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ((regs.h << 8) | regs.l, 0x8001);
  EXPECT_NE(regs.f & F_S, 0);
  EXPECT_NE(regs.f & F_P, 0);
  EXPECT_EQ(regs.f & F_C, 0);
}

TEST(CpuZ80Ed, NegIsZeroMinusA) {
  Z80Rig rig;
  rig.load(0x0000, {0x3E, 0x01, 0xED, 0x44});
  rig.run(20);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.a, 0xFF);
  EXPECT_NE(regs.f & F_C, 0);
  EXPECT_NE(regs.f & F_N, 0);
}

TEST(CpuZ80Ed, LdAIUsesIff2ForParity) {
  Z80Rig rig;
  rig.load(0x0000, {0xFB, 0xED, 0x57});
  rig.run(20);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.a, 0);
  EXPECT_NE(regs.f & F_Z, 0);
  EXPECT_NE(regs.f & F_P, 0);
}

TEST(CpuZ80Ed, RldRotatesNibbles) {
  Z80Rig rig;
  // LD A,$12; LD HL,$9000; (HL)=$34; RLD → A=$13，(HL)=$42。
  rig.load(0x0000, {0x3E, 0x12, 0x21, 0x00, 0x90, 0xED, 0x6F});
  rig.mem[0x9000] = 0x34;
  rig.run(40);
  EXPECT_EQ(rig.cpu.registers().a, 0x13);
  EXPECT_EQ(rig.mem[0x9000], 0x42);
}

TEST(CpuZ80Block, LdirCopiesAndClearsParityAtEnd) {
  Z80Rig rig;
  // LD HL,$8000; LD DE,$9000; LD BC,$0003; LDIR。
  rig.load(0x0000, {0x21, 0x00, 0x80, 0x11, 0x00, 0x90, 0x01, 0x03, 0x00, 0xED, 0xB0});
  rig.load(0x8000, {0x11, 0x22, 0x33});
  rig.run(200);
  EXPECT_EQ(rig.mem[0x9000], 0x11);
  EXPECT_EQ(rig.mem[0x9002], 0x33);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ((regs.b << 8) | regs.c, 0);
  EXPECT_EQ(regs.f & F_P, 0);
  EXPECT_EQ(regs.f & (F_H | F_N), 0);
}

TEST(CpuZ80Block, CpirStopsOnMatch) {
  Z80Rig rig;
  // LD A,$22; LD HL,$8000; LD BC,$0004; CPIR：在第二个字节匹配处停下。
  rig.load(0x0000, {0x3E, 0x22, 0x21, 0x00, 0x80, 0x01, 0x04, 0x00, 0xED, 0xB1});
  rig.load(0x8000, {0x11, 0x22, 0x33, 0x44});
  rig.run(200);
  const auto regs = rig.cpu.registers();
  EXPECT_NE(regs.f & F_Z, 0);
  EXPECT_EQ((regs.h << 8) | regs.l, 0x8002);
  EXPECT_EQ((regs.b << 8) | regs.c, 0x0002);
}

TEST(CpuZ80Io, InFromCReadsZeroAndSetsFlags) {
  Z80Rig rig;
  rig.load(0x0000, {0xED, 0x40});
  rig.run(20);
  const auto regs = rig.cpu.registers();
  EXPECT_EQ(regs.b, 0);
  EXPECT_NE(regs.f & F_Z, 0);
  EXPECT_NE(regs.f & F_P, 0);
  EXPECT_EQ(regs.f & (F_H | F_N), 0);
}

// ---------------------------------------------------------------- 时序

TEST(CpuZ80Timing, DocumentedTStateCounts) {
  Z80Rig rig;
  rig.load(0x0000, {0x00});
  EXPECT_EQ(rig.run(4), 4u);  // NOP
  rig.load(0x0001, {0xDD, 0x7E, 0x05});
  rig.startAt(0x0001);
  EXPECT_EQ(rig.run(19), 19u);  // LD A,(IX+5)
  rig.load(0x0004, {0xDD, 0xCB, 0x00, 0x86});
  rig.startAt(0x0004);
  EXPECT_EQ(rig.run(23), 23u);  // RES 0,(IX+0),B
}

}  // namespace