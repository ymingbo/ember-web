/*
 * ------------------------------------------------------------------------
 * 名称：cpu-z80.cpp
 * 说明：Z80 CPU 核的实现：全部文档化指令与未文档化的标志位 3、位 5 规则，
 *       T 状态时序；HALT 无中断可解除，run 把剩余预算作为内部周期耗掉。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/cpu-z80/cpu-z80.hpp"

#include <utility>

namespace ember::logic::hardware {

namespace hw = contracts::hardware;

CpuZ80::CpuZ80(hw::Z80Bus& bus) : bus_(bus) {}

void CpuZ80::reset() {
  pc_ = 0;
  sp_ = 0xFFFF;
  ix_ = 0xFFFF;
  iy_ = 0xFFFF;
  wz_ = 0;
  a_ = f_ = b_ = c_ = d_ = e_ = h_ = l_ = 0xFF;
  a2_ = f2_ = b2_ = c2_ = d2_ = e2_ = h2_ = l2_ = 0xFF;
  i_ = 0;
  r_ = 0;
  iff1_ = false;
  iff2_ = false;
  im_ = 0;
  halted_ = false;
  prefix_ = 0;
}

hw::Z80Registers CpuZ80::registers() const {
  hw::Z80Registers regs;
  regs.pc = pc_;
  regs.sp = sp_;
  regs.a = a_;
  regs.f = f_;
  regs.b = b_;
  regs.c = c_;
  regs.d = d_;
  regs.e = e_;
  regs.h = h_;
  regs.l = l_;
  regs.a2 = a2_;
  regs.f2 = f2_;
  regs.b2 = b2_;
  regs.c2 = c2_;
  regs.d2 = d2_;
  regs.e2 = e2_;
  regs.h2 = h2_;
  regs.l2 = l2_;
  regs.ix = ix_;
  regs.iy = iy_;
  regs.i = i_;
  regs.r = r_;
  regs.iff1 = iff1_;
  regs.iff2 = iff2_;
  regs.im = im_;
  regs.halted = halted_;
  regs.cycles = cycles_;
  return regs;
}

void CpuZ80::setRegisters(const hw::Z80Registers& regs) {
  pc_ = regs.pc;
  sp_ = regs.sp;
  a_ = regs.a;
  f_ = regs.f;
  b_ = regs.b;
  c_ = regs.c;
  d_ = regs.d;
  e_ = regs.e;
  h_ = regs.h;
  l_ = regs.l;
  a2_ = regs.a2;
  f2_ = regs.f2;
  b2_ = regs.b2;
  c2_ = regs.c2;
  d2_ = regs.d2;
  e2_ = regs.e2;
  h2_ = regs.h2;
  l2_ = regs.l2;
  ix_ = regs.ix;
  iy_ = regs.iy;
  i_ = regs.i;
  r_ = regs.r;
  iff1_ = regs.iff1;
  iff2_ = regs.iff2;
  im_ = regs.im;
  halted_ = regs.halted;
}

void CpuZ80::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("Z80C"));
  out.u16(pc_);
  out.u16(sp_);
  out.u16(ix_);
  out.u16(iy_);
  out.u16(wz_);
  const std::uint8_t main[8] = {a_, f_, b_, c_, d_, e_, h_, l_};
  const std::uint8_t shadow[8] = {a2_, f2_, b2_, c2_, d2_, e2_, h2_, l2_};
  out.bytes(main);
  out.bytes(shadow);
  out.u8(i_);
  out.u8(r_);
  out.boolean(iff1_);
  out.boolean(iff2_);
  out.u8(im_);
  out.boolean(halted_);
  out.u64(cycles_);
  out.u8(prefix_);
}

void CpuZ80::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("Z80C"));
  const std::uint16_t pc = in.u16();
  const std::uint16_t sp = in.u16();
  const std::uint16_t ix = in.u16();
  const std::uint16_t iy = in.u16();
  const std::uint16_t wz = in.u16();
  std::uint8_t main[8];
  std::uint8_t shadow[8];
  in.bytes(main);
  in.bytes(shadow);
  const std::uint8_t i = in.u8();
  const std::uint8_t r = in.u8();
  const bool iff1 = in.boolean();
  const bool iff2 = in.boolean();
  const std::uint8_t im = in.u8();
  const bool halted = in.boolean();
  const std::uint64_t cycles = in.u64();
  const std::uint8_t prefix = in.u8();
  if (im > 2) throw hw::StateReader::corrupt("Z80 的中断模式超出范围");
  if (prefix != 0 && prefix != 0xDD && prefix != 0xFD) throw hw::StateReader::corrupt("Z80 的指令前缀不合法");
  pc_ = pc;
  sp_ = sp;
  ix_ = ix;
  iy_ = iy;
  wz_ = wz;
  a_ = main[0];
  f_ = main[1];
  b_ = main[2];
  c_ = main[3];
  d_ = main[4];
  e_ = main[5];
  h_ = main[6];
  l_ = main[7];
  a2_ = shadow[0];
  f2_ = shadow[1];
  b2_ = shadow[2];
  c2_ = shadow[3];
  d2_ = shadow[4];
  e2_ = shadow[5];
  h2_ = shadow[6];
  l2_ = shadow[7];
  i_ = i;
  r_ = r;
  iff1_ = iff1;
  iff2_ = iff2;
  im_ = im;
  halted_ = halted;
  cycles_ = cycles;
  prefix_ = prefix;
}

std::uint32_t CpuZ80::run(std::uint32_t tstates) {
  const std::uint64_t start = cycles_;
  if (halted_) {
    // 没有中断源，HALT 不会解除：剩余预算作为内部周期耗掉，机器保持挂起。
    idle(tstates);
    return tstates;
  }
  while (cycles_ - start < tstates) {
    if (yield_ && yield_()) break;
    step();
    if (halted_) {
      const std::uint64_t used = cycles_ - start;
      if (used < tstates) idle(static_cast<unsigned>(tstates - used));
      break;
    }
  }
  return static_cast<std::uint32_t>(cycles_ - start);
}

// ---------------------------------------------------------------- 总线周期

std::uint8_t CpuZ80::m1() {
  const std::uint8_t value = bus_.read(pc_, 4);
  ++pc_;
  bumpR();
  cycles_ += 4;
  return value;
}

std::uint8_t CpuZ80::rd(std::uint16_t address) {
  const std::uint8_t value = bus_.read(address, 3);
  cycles_ += 3;
  return value;
}

void CpuZ80::wr(std::uint16_t address, std::uint8_t value) {
  bus_.write(address, value, 3);
  cycles_ += 3;
}

std::uint8_t CpuZ80::nextByte() {
  const std::uint8_t value = bus_.read(pc_, 3);
  ++pc_;
  cycles_ += 3;
  return value;
}

std::uint16_t CpuZ80::nextWord() {
  const std::uint8_t lo = nextByte();
  const std::uint8_t hi = nextByte();
  wz_ = static_cast<std::uint16_t>((hi << 8) | lo);
  return wz_;
}

// ---------------------------------------------------------------- 寄存器

std::uint16_t CpuZ80::xy() const {
  if (prefix_ == 0xDD) return ix_;
  if (prefix_ == 0xFD) return iy_;
  return hl();
}

void CpuZ80::setXY(std::uint16_t v) {
  if (prefix_ == 0xDD) {
    ix_ = v;
  } else if (prefix_ == 0xFD) {
    iy_ = v;
  } else {
    setHL(v);
  }
}

std::uint8_t CpuZ80::reg8(unsigned idx) const {
  switch (idx) {
    case 0: return b_;
    case 1: return c_;
    case 2: return d_;
    case 3: return e_;
    case 4:
      if (prefix_ == 0xDD) return static_cast<std::uint8_t>(ix_ >> 8);
      if (prefix_ == 0xFD) return static_cast<std::uint8_t>(iy_ >> 8);
      return h_;
    case 5:
      if (prefix_ == 0xDD) return static_cast<std::uint8_t>(ix_);
      if (prefix_ == 0xFD) return static_cast<std::uint8_t>(iy_);
      return l_;
    default: return a_;
  }
}

void CpuZ80::setReg8(unsigned idx, std::uint8_t value) {
  switch (idx) {
    case 0: b_ = value; break;
    case 1: c_ = value; break;
    case 2: d_ = value; break;
    case 3: e_ = value; break;
    case 4:
      if (prefix_ == 0xDD) {
        ix_ = static_cast<std::uint16_t>((value << 8) | (ix_ & 0xFFU));
      } else if (prefix_ == 0xFD) {
        iy_ = static_cast<std::uint16_t>((value << 8) | (iy_ & 0xFFU));
      } else {
        h_ = value;
      }
      break;
    case 5:
      if (prefix_ == 0xDD) {
        ix_ = static_cast<std::uint16_t>((ix_ & 0xFF00U) | value);
      } else if (prefix_ == 0xFD) {
        iy_ = static_cast<std::uint16_t>((iy_ & 0xFF00U) | value);
      } else {
        l_ = value;
      }
      break;
    default: a_ = value; break;
  }
}

// ---------------------------------------------------------------- 标志与运算

bool CpuZ80::parity(std::uint8_t value) {
  unsigned bits = 0;
  for (unsigned bit = 0; bit < 8; ++bit) bits += (value >> bit) & 1U;
  return (bits & 1U) == 0;
}

void CpuZ80::setSZXY(std::uint8_t value) {
  f_ = static_cast<std::uint8_t>((f_ & ~(FLAG_S | FLAG_Z | FLAG_X | FLAG_Y)) | (value & (FLAG_S | FLAG_X | FLAG_Y)) | (value == 0 ? FLAG_Z : 0));
}

void CpuZ80::add8(std::uint8_t value, bool withCarry) {
  const unsigned carryIn = withCarry && (f_ & FLAG_C) ? 1U : 0U;
  const unsigned result = a_ + value + carryIn;
  const auto res8 = static_cast<std::uint8_t>(result);
  const bool half = ((a_ & 0xFU) + (value & 0xFU) + carryIn) > 0xFU;
  const bool overflow = ((a_ ^ ~value) & (a_ ^ res8) & 0x80U) != 0;
  f_ = static_cast<std::uint8_t>((result & 0x100U ? FLAG_C : 0) | (half ? FLAG_H : 0) | (overflow ? FLAG_P : 0));
  setSZXY(res8);
  a_ = res8;
}

void CpuZ80::sub8(std::uint8_t value, bool withCarry, bool compareOnly) {
  const unsigned carryIn = withCarry && (f_ & FLAG_C) ? 1U : 0U;
  const unsigned result = a_ - value - carryIn;
  const auto res8 = static_cast<std::uint8_t>(result);
  const unsigned halfBits = (a_ & 0xFU) - (value & 0xFU) - carryIn;
  const bool half = halfBits > 0xFU;
  const bool overflow = ((a_ ^ value) & (a_ ^ res8) & 0x80U) != 0;
  f_ = static_cast<std::uint8_t>(FLAG_N | (result & 0x100U ? FLAG_C : 0) | (half ? FLAG_H : 0) | (overflow ? FLAG_P : 0));
  // CP 的位 3、位 5 取自操作数，其余运算取自结果。
  setSZXY(res8);
  if (compareOnly) {
    f_ = static_cast<std::uint8_t>((f_ & ~(FLAG_X | FLAG_Y)) | (value & (FLAG_X | FLAG_Y)));
  } else {
    a_ = res8;
  }
}

void CpuZ80::and8(std::uint8_t value) {
  a_ &= value;
  f_ = static_cast<std::uint8_t>(FLAG_H | (parity(a_) ? FLAG_P : 0));
  setSZXY(a_);
}

void CpuZ80::or8(std::uint8_t value) {
  a_ |= value;
  f_ = parity(a_) ? FLAG_P : 0;
  setSZXY(a_);
}

void CpuZ80::xor8(std::uint8_t value) {
  a_ ^= value;
  f_ = parity(a_) ? FLAG_P : 0;
  setSZXY(a_);
}

void CpuZ80::inc8(std::uint8_t value) {
  const auto res = static_cast<std::uint8_t>(value + 1);
  f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | ((res & 0xFU) == 0 ? FLAG_H : 0) | (res == 0x80 ? FLAG_P : 0));
  setSZXY(res);
}

void CpuZ80::dec8(std::uint8_t value) {
  const auto res = static_cast<std::uint8_t>(value - 1);
  f_ = static_cast<std::uint8_t>(FLAG_N | (f_ & FLAG_C) | ((res & 0xFU) == 0xF ? FLAG_H : 0) | (res == 0x7F ? FLAG_P : 0));
  setSZXY(res);
}

std::uint8_t CpuZ80::rotate(unsigned op, std::uint8_t value) {
  unsigned result = 0;
  bool carry = false;
  const bool oldCarry = (f_ & FLAG_C) != 0;
  switch (op) {
    case 0:  // RLC
      carry = (value & 0x80U) != 0;
      result = (value << 1) | (carry ? 1U : 0U);
      break;
    case 1:  // RRC
      carry = (value & 1U) != 0;
      result = (value >> 1) | (carry ? 0x80U : 0U);
      break;
    case 2:  // RL
      carry = (value & 0x80U) != 0;
      result = (value << 1) | (oldCarry ? 1U : 0U);
      break;
    case 3:  // RR
      carry = (value & 1U) != 0;
      result = (value >> 1) | (oldCarry ? 0x80U : 0U);
      break;
    case 4:  // SLA
      carry = (value & 0x80U) != 0;
      result = value << 1;
      break;
    case 5:  // SRA
      carry = (value & 1U) != 0;
      result = (value >> 1) | (value & 0x80U);
      break;
    case 6:  // SLL（未文档化）
      carry = (value & 0x80U) != 0;
      result = (value << 1) | 1U;
      break;
    default:  // SRL
      carry = (value & 1U) != 0;
      result = value >> 1;
      break;
  }
  const auto res8 = static_cast<std::uint8_t>(result);
  f_ = static_cast<std::uint8_t>((carry ? FLAG_C : 0) | (parity(res8) ? FLAG_P : 0));
  setSZXY(res8);
  return res8;
}

void CpuZ80::daa() {
  const std::uint8_t a = a_;
  const bool subtract = (f_ & FLAG_N) != 0;
  const bool oldCarry = (f_ & FLAG_C) != 0;
  const bool oldHalf = (f_ & FLAG_H) != 0;
  unsigned correction = 0;
  bool carry = oldCarry;
  if (oldHalf || (a & 0xFU) > 9) correction |= 0x06U;
  if (oldCarry || a > 0x99U) {
    correction |= 0x60U;
    carry = true;
  }
  const auto res = static_cast<std::uint8_t>(subtract ? a - correction : a + correction);
  const bool half = subtract ? (oldHalf && (a & 0xFU) < 6) : ((a & 0xFU) > 9);
  a_ = res;
  f_ = static_cast<std::uint8_t>((subtract ? FLAG_N : 0) | (carry ? FLAG_C : 0) | (half ? FLAG_H : 0) | (parity(res) ? FLAG_P : 0));
  setSZXY(res);
}

void CpuZ80::addHL(std::uint16_t value) {
  const std::uint16_t base = hl();
  wz_ = static_cast<std::uint16_t>(base + 1);
  const unsigned result = base + value;
  const bool half = ((base & 0xFFFU) + (value & 0xFFFU)) > 0xFFFU;
  f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P)) | (result & 0x10000U ? FLAG_C : 0) | (half ? FLAG_H : 0) | ((result >> 8) & (FLAG_X | FLAG_Y)));
  setHL(static_cast<std::uint16_t>(result));
}

void CpuZ80::addXY(std::uint16_t value) {
  const std::uint16_t base = xy();
  wz_ = static_cast<std::uint16_t>(base + 1);
  const unsigned result = base + value;
  const bool half = ((base & 0xFFFU) + (value & 0xFFFU)) > 0xFFFU;
  f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P)) | (result & 0x10000U ? FLAG_C : 0) | (half ? FLAG_H : 0) | ((result >> 8) & (FLAG_X | FLAG_Y)));
  setXY(static_cast<std::uint16_t>(result));
}

void CpuZ80::adcHL(std::uint16_t value) {
  const std::uint16_t base = hl();
  wz_ = static_cast<std::uint16_t>(base + 1);
  const unsigned carryIn = (f_ & FLAG_C) ? 1U : 0U;
  const unsigned result = base + value + carryIn;
  const auto res16 = static_cast<std::uint16_t>(result);
  const bool half = ((base & 0xFFFU) + (value & 0xFFFU) + carryIn) > 0xFFFU;
  const bool overflow = ((base ^ ~value) & (base ^ res16) & 0x8000U) != 0;
  f_ = static_cast<std::uint8_t>((result & 0x10000U ? FLAG_C : 0) | (half ? FLAG_H : 0) | (overflow ? FLAG_P : 0) | ((res16 >> 8) & (FLAG_X | FLAG_Y)) | (res16 & 0x8000U ? FLAG_S : 0) | (res16 == 0 ? FLAG_Z : 0));
  setHL(res16);
}

void CpuZ80::sbcHL(std::uint16_t value) {
  const std::uint16_t base = hl();
  wz_ = static_cast<std::uint16_t>(base + 1);
  const unsigned carryIn = (f_ & FLAG_C) ? 1U : 0U;
  const unsigned result = base - value - carryIn;
  const auto res16 = static_cast<std::uint16_t>(result);
  const unsigned halfBits = (base & 0xFFFU) - (value & 0xFFFU) - carryIn;
  const bool half = halfBits > 0xFFFU;
  const bool overflow = ((base ^ value) & (base ^ res16) & 0x8000U) != 0;
  f_ = static_cast<std::uint8_t>(FLAG_N | (result & 0x10000U ? FLAG_C : 0) | (half ? FLAG_H : 0) | (overflow ? FLAG_P : 0) | ((res16 >> 8) & (FLAG_X | FLAG_Y)) | (res16 & 0x8000U ? FLAG_S : 0) | (res16 == 0 ? FLAG_Z : 0));
  setHL(res16);
}

// ---------------------------------------------------------------- 栈

void CpuZ80::push(std::uint16_t value) {
  --sp_;
  wr(sp_, static_cast<std::uint8_t>(value >> 8));
  --sp_;
  wr(sp_, static_cast<std::uint8_t>(value));
}

std::uint16_t CpuZ80::pop() {
  const std::uint8_t lo = rd(sp_);
  ++sp_;
  const std::uint8_t hi = rd(sp_);
  ++sp_;
  return static_cast<std::uint16_t>((hi << 8) | lo);
}

// ---------------------------------------------------------------- 指令

void CpuZ80::step() {
  prefix_ = 0;
  std::uint8_t op = m1();
  while (op == 0xDD || op == 0xFD) {
    prefix_ = op;
    op = m1();
    if (op == 0xCB) {
      // DD CB / FD CB：偏移与操作码都不是取指周期。
      const auto offset = static_cast<std::int8_t>(nextByte());
      const std::uint16_t address = static_cast<std::uint16_t>(xy() + offset);
      wz_ = address;
      const std::uint8_t cbOp = bus_.read(pc_, 4);
      ++pc_;
      cycles_ += 4;
      idle(2);
      executeIndexedCB(address, cbOp);
      return;
    }
    if (op == 0xDD || op == 0xFD) continue;
    break;
  }
  executeMain(op);
}

void CpuZ80::executeMain(std::uint8_t op) {
  // 0x40-0xBF：LD 与 ALU；其余操作码走主开关。
  if (op >= 0x40 && op <= 0xBF && op != 0x76) {
    const unsigned dst = (op >> 3) & 7U;
    const unsigned src = op & 7U;
    const bool memoryOperand = src == 6 || (op < 0x80 && dst == 6);
    std::uint16_t address = hl();
    if (memoryOperand) {
      if (prefix_ != 0) {
        const auto offset = static_cast<std::int8_t>(nextByte());
        address = static_cast<std::uint16_t>(xy() + offset);
        wz_ = address;
        idle(5);
      }
    }
    if (op < 0x80) {
      // LD：操作数是 (HL)/(IX+d) 时，另一侧用真实寄存器（H、L 不被前缀替换）。
      if (dst == 6) {
        const std::uint8_t savedPrefix = prefix_;
        prefix_ = 0;
        const std::uint8_t value = reg8(src);
        prefix_ = savedPrefix;
        wr(address, value);
      } else {
        std::uint8_t value = 0;
        if (src == 6) {
          value = rd(address);
        } else {
          const std::uint8_t savedPrefix = prefix_;
          if (memoryOperand) prefix_ = 0;
          value = reg8(src);
          prefix_ = savedPrefix;
        }
        const std::uint8_t savedPrefix = prefix_;
        if (memoryOperand) prefix_ = 0;
        setReg8(dst, value);
        prefix_ = savedPrefix;
      }
    } else {
      const std::uint8_t value = src == 6 ? rd(address) : reg8(src);
      switch ((op >> 3) & 7U) {
        case 0: add8(value, false); break;
        case 1: add8(value, true); break;
        case 2: sub8(value, false, false); break;
        case 3: sub8(value, true, false); break;
        case 4: and8(value); break;
        case 5: xor8(value); break;
        case 6: or8(value); break;
        default: sub8(value, false, true); break;
      }
    }
    return;
  }

  switch (op) {
    case 0x00:  // NOP
      break;
    case 0x01: setBC(nextWord()); break;
    case 0x11: setDE(nextWord()); break;
    case 0x21: setXY(nextWord()); break;
    case 0x31: sp_ = nextWord(); break;
    case 0x02:  // LD (BC),A
      wr(bc(), a_);
      wz_ = static_cast<std::uint16_t>(((a_ + 1) << 8) | ((bc() + 1) & 0xFFU));
      break;
    case 0x12:  // LD (DE),A
      wr(de(), a_);
      wz_ = static_cast<std::uint16_t>(((a_ + 1) << 8) | ((de() + 1) & 0xFFU));
      break;
    case 0x0A:  // LD A,(BC)
      a_ = rd(bc());
      wz_ = static_cast<std::uint16_t>(bc() + 1);
      break;
    case 0x1A:  // LD A,(DE)
      a_ = rd(de());
      wz_ = static_cast<std::uint16_t>(de() + 1);
      break;
    case 0x22: {  // LD (nn),HL/IX/IY
      const std::uint16_t address = nextWord();
      const std::uint16_t value = xy();
      wr(address, static_cast<std::uint8_t>(value));
      wr(static_cast<std::uint16_t>(address + 1), static_cast<std::uint8_t>(value >> 8));
      wz_ = static_cast<std::uint16_t>(address + 1);
      break;
    }
    case 0x2A: {  // LD HL/IX/IY,(nn)
      const std::uint16_t address = nextWord();
      const std::uint8_t lo = rd(address);
      const std::uint8_t hi = rd(static_cast<std::uint16_t>(address + 1));
      setXY(static_cast<std::uint16_t>((hi << 8) | lo));
      wz_ = static_cast<std::uint16_t>(address + 1);
      break;
    }
    case 0x32: {  // LD (nn),A
      const std::uint16_t address = nextWord();
      wr(address, a_);
      wz_ = static_cast<std::uint16_t>(((a_ + 1) << 8) | ((address + 1) & 0xFFU));
      break;
    }
    case 0x3A: {  // LD A,(nn)
      const std::uint16_t address = nextWord();
      a_ = rd(address);
      wz_ = static_cast<std::uint16_t>(address + 1);
      break;
    }
    case 0x03: setBC(static_cast<std::uint16_t>(bc() + 1)); idle(2); break;
    case 0x13: setDE(static_cast<std::uint16_t>(de() + 1)); idle(2); break;
    case 0x23: setXY(static_cast<std::uint16_t>(xy() + 1)); idle(2); break;
    case 0x33: sp_ = static_cast<std::uint16_t>(sp_ + 1); idle(2); break;
    case 0x0B: setBC(static_cast<std::uint16_t>(bc() - 1)); idle(2); break;
    case 0x1B: setDE(static_cast<std::uint16_t>(de() - 1)); idle(2); break;
    case 0x2B: setXY(static_cast<std::uint16_t>(xy() - 1)); idle(2); break;
    case 0x3B: sp_ = static_cast<std::uint16_t>(sp_ - 1); idle(2); break;
    case 0x09: addXY(bc()); idle(7); break;
    case 0x19: addXY(de()); idle(7); break;
    case 0x29: addXY(xy()); idle(7); break;
    case 0x39: addXY(sp_); idle(7); break;
    case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C:
    case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D: {
      // INC/DEC r 或 (HL)/(IX+d)
      const unsigned idx = (op >> 3) & 7U;
      const bool increment = (op & 1U) == 0;
      if (idx == 6) {
        std::uint16_t address = hl();
        if (prefix_ != 0) {
          const auto offset = static_cast<std::int8_t>(nextByte());
          address = static_cast<std::uint16_t>(xy() + offset);
          wz_ = address;
          idle(5);
        }
        const std::uint8_t value = rd(address);
        idle(1);
        const auto res = static_cast<std::uint8_t>(increment ? value + 1 : value - 1);
        if (increment) {
          inc8(value);
        } else {
          dec8(value);
        }
        wr(address, res);
      } else {
        const std::uint8_t value = reg8(idx);
        if (increment) {
          inc8(value);
          setReg8(idx, static_cast<std::uint8_t>(value + 1));
        } else {
          dec8(value);
          setReg8(idx, static_cast<std::uint8_t>(value - 1));
        }
      }
      break;
    }
    case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E: {
      // LD r,n 或 (HL)/(IX+d),n
      const unsigned idx = (op >> 3) & 7U;
      if (idx == 6) {
        std::uint16_t address = hl();
        if (prefix_ != 0) {
          const auto offset = static_cast<std::int8_t>(nextByte());
          address = static_cast<std::uint16_t>(xy() + offset);
          wz_ = address;
          const std::uint8_t value = nextByte();
          idle(2);
          wr(address, value);
        } else {
          const std::uint8_t value = nextByte();
          wr(address, value);
        }
      } else {
        setReg8(idx, nextByte());
      }
      break;
    }
    case 0x07: {  // RLCA
      const bool carry = (a_ & 0x80U) != 0;
      a_ = static_cast<std::uint8_t>((a_ << 1) | (carry ? 1U : 0U));
      f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P)) | (carry ? FLAG_C : 0) | (a_ & (FLAG_X | FLAG_Y)));
      break;
    }
    case 0x0F: {  // RRCA
      const bool carry = (a_ & 1U) != 0;
      a_ = static_cast<std::uint8_t>((a_ >> 1) | (carry ? 0x80U : 0U));
      f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P)) | (carry ? FLAG_C : 0) | (a_ & (FLAG_X | FLAG_Y)));
      break;
    }
    case 0x17: {  // RLA
      const bool carry = (a_ & 0x80U) != 0;
      a_ = static_cast<std::uint8_t>((a_ << 1) | ((f_ & FLAG_C) ? 1U : 0U));
      f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P)) | (carry ? FLAG_C : 0) | (a_ & (FLAG_X | FLAG_Y)));
      break;
    }
    case 0x1F: {  // RRA
      const bool carry = (a_ & 1U) != 0;
      a_ = static_cast<std::uint8_t>((a_ >> 1) | ((f_ & FLAG_C) ? 0x80U : 0U));
      f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P)) | (carry ? FLAG_C : 0) | (a_ & (FLAG_X | FLAG_Y)));
      break;
    }
    case 0x08:  // EX AF,AF'
      std::swap(a_, a2_);
      std::swap(f_, f2_);
      break;
    case 0x10: {  // DJNZ
      idle(1);
      const auto offset = static_cast<std::int8_t>(nextByte());
      --b_;
      if (b_ != 0) {
        pc_ = static_cast<std::uint16_t>(pc_ + offset);
        wz_ = pc_;
        idle(5);
      }
      break;
    }
    case 0x18: {  // JR
      const auto offset = static_cast<std::int8_t>(nextByte());
      pc_ = static_cast<std::uint16_t>(pc_ + offset);
      wz_ = pc_;
      idle(5);
      break;
    }
    case 0x20: case 0x28: case 0x30: case 0x38: {
      // JR NZ/Z/NC/C
      const auto offset = static_cast<std::int8_t>(nextByte());
      const bool taken = (op == 0x20 && !(f_ & FLAG_Z)) || (op == 0x28 && (f_ & FLAG_Z)) || (op == 0x30 && !(f_ & FLAG_C)) || (op == 0x38 && (f_ & FLAG_C));
      if (taken) {
        pc_ = static_cast<std::uint16_t>(pc_ + offset);
        wz_ = pc_;
        idle(5);
      }
      break;
    }
    case 0x27: daa(); break;
    case 0x2F:  // CPL
      a_ = static_cast<std::uint8_t>(~a_);
      f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P | FLAG_C)) | FLAG_H | FLAG_N | (a_ & (FLAG_X | FLAG_Y)));
      break;
    case 0x37:  // SCF
      f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P)) | ((f_ | a_) & (FLAG_X | FLAG_Y)) | FLAG_C);
      break;
    case 0x3F:  // CCF
      f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_P)) | ((f_ | a_) & (FLAG_X | FLAG_Y)) | ((f_ & FLAG_C) ? FLAG_H : 0) | ((f_ & FLAG_C) ? 0 : FLAG_C));
      break;
    case 0x76:  // HALT
      halted_ = true;
      --pc_;
      break;
    case 0xC0: case 0xC8: case 0xD0: case 0xD8: case 0xE0: case 0xE8: case 0xF0: case 0xF8: {
      // RET NZ/Z/NC/C/PO/PE/P/M
      idle(1);
      const unsigned bit = (op >> 3) & 7U;
      const bool flag = (bit == 0 && !(f_ & FLAG_Z)) || (bit == 1 && (f_ & FLAG_Z)) || (bit == 2 && !(f_ & FLAG_C)) || (bit == 3 && (f_ & FLAG_C)) || (bit == 4 && !(f_ & FLAG_P)) ||
                        (bit == 5 && (f_ & FLAG_P)) || (bit == 6 && !(f_ & FLAG_S)) || (bit == 7 && (f_ & FLAG_S));
      if (flag) {
        pc_ = pop();
        wz_ = pc_;
      }
      break;
    }
    case 0xC1: setBC(pop()); break;
    case 0xD1: setDE(pop()); break;
    case 0xE1: setXY(pop()); break;
    case 0xF1: setAF(pop()); break;
    case 0xC5: idle(1); push(bc()); break;
    case 0xD5: idle(1); push(de()); break;
    case 0xE5: idle(1); push(xy()); break;
    case 0xF5: idle(1); push(af()); break;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA: case 0xE2: case 0xEA: case 0xF2: case 0xFA: {
      // JP cc,nn（取字总是执行，WZ 总是更新）
      const std::uint16_t address = nextWord();
      const unsigned bit = (op >> 3) & 7U;
      const bool flag = (bit == 0 && !(f_ & FLAG_Z)) || (bit == 1 && (f_ & FLAG_Z)) || (bit == 2 && !(f_ & FLAG_C)) || (bit == 3 && (f_ & FLAG_C)) || (bit == 4 && !(f_ & FLAG_P)) ||
                        (bit == 5 && (f_ & FLAG_P)) || (bit == 6 && !(f_ & FLAG_S)) || (bit == 7 && (f_ & FLAG_S));
      if (flag) pc_ = address;
      break;
    }
    case 0xC3: pc_ = nextWord(); break;
    case 0xC4: case 0xCC: case 0xD4: case 0xDC: case 0xE4: case 0xEC: case 0xF4: case 0xFC: {
      // CALL cc,nn
      const std::uint16_t address = nextWord();
      const unsigned bit = (op >> 3) & 7U;
      const bool flag = (bit == 0 && !(f_ & FLAG_Z)) || (bit == 1 && (f_ & FLAG_Z)) || (bit == 2 && !(f_ & FLAG_C)) || (bit == 3 && (f_ & FLAG_C)) || (bit == 4 && !(f_ & FLAG_P)) ||
                        (bit == 5 && (f_ & FLAG_P)) || (bit == 6 && !(f_ & FLAG_S)) || (bit == 7 && (f_ & FLAG_S));
      if (flag) {
        idle(1);
        push(pc_);
        pc_ = address;
      }
      break;
    }
    case 0xCD: {  // CALL nn
      const std::uint16_t address = nextWord();
      idle(1);
      push(pc_);
      pc_ = address;
      break;
    }
    case 0xC6: add8(nextByte(), false); break;
    case 0xCE: add8(nextByte(), true); break;
    case 0xD6: sub8(nextByte(), false, false); break;
    case 0xDE: sub8(nextByte(), true, false); break;
    case 0xE6: and8(nextByte()); break;
    case 0xEE: xor8(nextByte()); break;
    case 0xF6: or8(nextByte()); break;
    case 0xFE: sub8(nextByte(), false, true); break;
    case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:
      // RST
      idle(1);
      push(pc_);
      pc_ = op & 0x38U;
      wz_ = pc_;
      break;
    case 0xC9:  // RET
      pc_ = pop();
      wz_ = pc_;
      break;
    case 0xCB: executeCB(); break;
    case 0xD3: {  // OUT (n),A：端口不接，写丢弃
      const std::uint8_t port = nextByte();
      wz_ = static_cast<std::uint16_t>((a_ << 8) | port);
      idle(4);
      break;
    }
    case 0xDB: {  // IN A,(n)：端口不接，读 0，标志不变
      const std::uint8_t port = nextByte();
      idle(4);
      a_ = 0;
      wz_ = static_cast<std::uint16_t>((a_ << 8) | ((port + 1) & 0xFFU));
      break;
    }
    case 0xD9:  // EXX
      std::swap(b_, b2_);
      std::swap(c_, c2_);
      std::swap(d_, d2_);
      std::swap(e_, e2_);
      std::swap(h_, h2_);
      std::swap(l_, l2_);
      break;
    case 0xE3: {  // EX (SP),HL/IX/IY
      const std::uint8_t lo = rd(sp_);
      const std::uint8_t hi = rd(static_cast<std::uint16_t>(sp_ + 1));
      idle(1);
      const std::uint16_t value = xy();
      wr(static_cast<std::uint16_t>(sp_ + 1), static_cast<std::uint8_t>(value >> 8));
      wr(sp_, static_cast<std::uint8_t>(value));
      idle(2);
      setXY(static_cast<std::uint16_t>((hi << 8) | lo));
      wz_ = xy();
      break;
    }
    case 0xE9: pc_ = xy(); break;
    case 0xEB: {  // EX DE,HL（不受前缀影响）
      std::swap(d_, h_);
      std::swap(e_, l_);
      break;
    }
    case 0xED:
      prefix_ = 0;
      executeED();
      break;
    case 0xF3: iff1_ = false; iff2_ = false; break;
    case 0xFB: iff1_ = true; iff2_ = true; break;
    case 0xF9:
      sp_ = xy();
      idle(2);
      break;
    default:
      // 未列出的操作码按 NOP 处理（文档化指令已全覆盖）。
      break;
  }
}

void CpuZ80::executeCB() {
  const std::uint8_t op = m1();
  const unsigned x = op >> 6;
  const unsigned y = (op >> 3) & 7U;
  const unsigned z = op & 7U;
  const std::uint8_t mask = static_cast<std::uint8_t>(1U << y);
  if (z == 6) {
    const std::uint8_t value = rd(hl());
    if (x == 1) {
      // BIT n,(HL)：位 3、位 5 取自 WZ 的高字节。
      idle(1);
      const bool zero = (value & mask) == 0;
      f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | FLAG_H | (zero ? (FLAG_Z | FLAG_P) : 0) | (y == 7 && !zero ? FLAG_S : 0) | ((wz_ >> 8) & (FLAG_X | FLAG_Y)));
    } else {
      std::uint8_t result = value;
      if (x == 0) {
        result = rotate(y, value);
      } else if (x == 2) {
        result = static_cast<std::uint8_t>(value & ~mask);
      } else {
        result = static_cast<std::uint8_t>(value | mask);
      }
      idle(1);
      wr(hl(), result);
    }
  } else {
    const std::uint8_t value = reg8(z);
    if (x == 1) {
      const bool zero = (value & mask) == 0;
      f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | FLAG_H | (zero ? (FLAG_Z | FLAG_P) : 0) | (y == 7 && !zero ? FLAG_S : 0) | (value & (FLAG_X | FLAG_Y)));
    } else if (x == 0) {
      setReg8(z, rotate(y, value));
    } else if (x == 2) {
      setReg8(z, static_cast<std::uint8_t>(value & ~mask));
    } else {
      setReg8(z, static_cast<std::uint8_t>(value | mask));
    }
  }
}

void CpuZ80::executeIndexedCB(std::uint16_t address, std::uint8_t op) {
  const unsigned x = op >> 6;
  const unsigned y = (op >> 3) & 7U;
  const unsigned z = op & 7U;
  const std::uint8_t mask = static_cast<std::uint8_t>(1U << y);
  const std::uint8_t value = rd(address);
  std::uint8_t result = value;
  if (x == 1) {
    // BIT n,(IX+d)：不写回；位 3、位 5 取自地址高字节。
    const bool zero = (value & mask) == 0;
    f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | FLAG_H | (zero ? (FLAG_Z | FLAG_P) : 0) | (y == 7 && !zero ? FLAG_S : 0) | ((address >> 8) & (FLAG_X | FLAG_Y)));
    return;
  }
  if (x == 0) {
    result = rotate(y, value);
  } else if (x == 2) {
    result = static_cast<std::uint8_t>(value & ~mask);
  } else {
    result = static_cast<std::uint8_t>(value | mask);
  }
  wr(address, result);
  // 未文档化：结果同时写入 z 指定的寄存器（z 为 6 时不写）。
  if (z != 6) {
    const std::uint8_t savedPrefix = prefix_;
    prefix_ = 0;
    setReg8(z, result);
    prefix_ = savedPrefix;
  }
}

void CpuZ80::executeED() {
  const std::uint8_t op = m1();
  switch (op) {
    case 0x40: case 0x48: case 0x50: case 0x58: case 0x60: case 0x68: case 0x70: case 0x78: {
      // IN r,(C)：端口不接，读 0；标志按读入值设置，C 保留。
      const unsigned idx = (op >> 3) & 7U;
      idle(4);
      const std::uint8_t value = 0;
      f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | (parity(value) ? FLAG_P : 0));
      setSZXY(value);
      if (idx != 6) setReg8(idx, value);
      wz_ = static_cast<std::uint16_t>(bc() + 1);
      break;
    }
    case 0x41: case 0x49: case 0x51: case 0x59: case 0x61: case 0x69: case 0x71: case 0x79:
      // OUT (C),r：端口不接，写丢弃。
      idle(4);
      wz_ = static_cast<std::uint16_t>(bc() + 1);
      break;
    case 0x42: sbcHL(bc()); idle(7); break;
    case 0x52: sbcHL(de()); idle(7); break;
    case 0x62: sbcHL(hl()); idle(7); break;
    case 0x72: sbcHL(sp_); idle(7); break;
    case 0x4A: adcHL(bc()); idle(7); break;
    case 0x5A: adcHL(de()); idle(7); break;
    case 0x6A: adcHL(hl()); idle(7); break;
    case 0x7A: adcHL(sp_); idle(7); break;
    case 0x43: case 0x53: case 0x63: case 0x73: {
      // LD (nn),rr
      const std::uint16_t address = nextWord();
      const unsigned idx = (op >> 4) & 3U;
      const std::uint16_t value = idx == 0 ? bc() : idx == 1 ? de() : idx == 2 ? hl() : sp_;
      wr(address, static_cast<std::uint8_t>(value));
      wr(static_cast<std::uint16_t>(address + 1), static_cast<std::uint8_t>(value >> 8));
      wz_ = static_cast<std::uint16_t>(address + 1);
      break;
    }
    case 0x4B: case 0x5B: case 0x6B: case 0x7B: {
      // LD rr,(nn)
      const std::uint16_t address = nextWord();
      const std::uint8_t lo = rd(address);
      const std::uint8_t hi = rd(static_cast<std::uint16_t>(address + 1));
      const auto value = static_cast<std::uint16_t>((hi << 8) | lo);
      const unsigned idx = (op >> 4) & 3U;
      if (idx == 0) {
        setBC(value);
      } else if (idx == 1) {
        setDE(value);
      } else if (idx == 2) {
        setHL(value);
      } else {
        sp_ = value;
      }
      wz_ = static_cast<std::uint16_t>(address + 1);
      break;
    }
    case 0x44: case 0x4C: case 0x54: case 0x5C: case 0x64: case 0x6C: case 0x74: case 0x7C: {
      // NEG
      const std::uint8_t value = a_;
      a_ = 0;
      sub8(value, false, false);
      break;
    }
    case 0x45: case 0x55: case 0x65: case 0x75: case 0x4D: case 0x5D: case 0x6D: case 0x7D:
      // RETN/RETI：没有中断源，都按 RET 处理，RETN 恢复 IFF1。
      if ((op & 0xF7U) == 0x45) iff1_ = iff2_;
      pc_ = pop();
      wz_ = pc_;
      break;
    case 0x46: case 0x4E: case 0x66: case 0x6E: im_ = 0; break;
    case 0x56: case 0x76: im_ = 1; break;
    case 0x5E: case 0x7E: im_ = 2; break;
    case 0x47:  // LD I,A
      idle(1);
      i_ = a_;
      break;
    case 0x4F:  // LD R,A
      idle(1);
      r_ = a_;
      break;
    case 0x57:  // LD A,I
      idle(1);
      a_ = i_;
      f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | (iff2_ ? FLAG_P : 0));
      setSZXY(a_);
      break;
    case 0x5F:  // LD A,R
      idle(1);
      a_ = r_;
      f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | (iff2_ ? FLAG_P : 0));
      setSZXY(a_);
      break;
    case 0x67: {  // RRD
      const std::uint8_t value = rd(hl());
      idle(4);
      wr(hl(), static_cast<std::uint8_t>((value >> 4) | (a_ << 4)));
      a_ = static_cast<std::uint8_t>((a_ & 0xF0U) | (value & 0xFU));
      f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | (parity(a_) ? FLAG_P : 0));
      setSZXY(a_);
      break;
    }
    case 0x6F: {  // RLD
      const std::uint8_t value = rd(hl());
      idle(4);
      wr(hl(), static_cast<std::uint8_t>((value << 4) | (a_ & 0xFU)));
      a_ = static_cast<std::uint8_t>((a_ & 0xF0U) | (value >> 4));
      f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | (parity(a_) ? FLAG_P : 0));
      setSZXY(a_);
      break;
    }
    case 0xA0: case 0xA8: case 0xB0: case 0xB8: {
      // LDI/LDD/LDIR/LDDR
      const bool increment = (op & 8U) == 0;
      const bool repeat = (op & 0x10U) != 0;
      const std::uint8_t value = rd(hl());
      wr(de(), value);
      idle(2);
      setHL(static_cast<std::uint16_t>(hl() + (increment ? 1 : -1)));
      setDE(static_cast<std::uint16_t>(de() + (increment ? 1 : -1)));
      setBC(static_cast<std::uint16_t>(bc() - 1));
      const std::uint8_t n = static_cast<std::uint8_t>(value + a_);
      f_ = static_cast<std::uint8_t>((f_ & (FLAG_S | FLAG_Z | FLAG_C)) | (bc() != 0 ? FLAG_P : 0) | (n & FLAG_X) | ((n & 0x02U) << 4));
      wz_ = static_cast<std::uint16_t>(bc() + (increment ? 1 : -1));
      if (repeat && bc() != 0) {
        idle(5);
        pc_ = static_cast<std::uint16_t>(pc_ - 2);
        wz_ = static_cast<std::uint16_t>(pc_ + 1);
      }
      break;
    }
    case 0xA1: case 0xA9: case 0xB1: case 0xB9: {
      // CPI/CPD/CPIR/CPDR
      const bool increment = (op & 8U) == 0;
      const bool repeat = (op & 0x10U) != 0;
      const std::uint8_t value = rd(hl());
      idle(5);
      const auto result = static_cast<std::uint8_t>(a_ - value);
      const unsigned halfBits = (a_ & 0xFU) - (value & 0xFU);
      const bool half = halfBits > 0xFU;
      setHL(static_cast<std::uint16_t>(hl() + (increment ? 1 : -1)));
      setBC(static_cast<std::uint16_t>(bc() - 1));
      const std::uint8_t n = static_cast<std::uint8_t>(result - (half ? 1 : 0));
      f_ = static_cast<std::uint8_t>((f_ & FLAG_C) | FLAG_N | (half ? FLAG_H : 0) | (bc() != 0 ? FLAG_P : 0) | (n & FLAG_X) | ((n & 0x02U) << 4) | (result & FLAG_S) | (result == 0 ? FLAG_Z : 0));
      wz_ = static_cast<std::uint16_t>(wz_ + (increment ? 1 : -1));
      if (repeat && bc() != 0 && !(f_ & FLAG_Z)) {
        idle(5);
        pc_ = static_cast<std::uint16_t>(pc_ - 2);
        wz_ = static_cast<std::uint16_t>(pc_ + 1);
      }
      break;
    }
    case 0xA2: case 0xAA: case 0xB2: case 0xBA: {
      // INI/IND/INIR/INDR：端口不接，读 0。
      const bool increment = (op & 8U) == 0;
      const bool repeat = (op & 0x10U) != 0;
      idle(1);
      idle(4);  // 端口读（不接，读 0）
      wr(hl(), 0);
      --b_;
      setHL(static_cast<std::uint16_t>(hl() + (increment ? 1 : -1)));
      f_ = static_cast<std::uint8_t>(FLAG_N | (b_ == 0 ? FLAG_Z : 0) | (b_ & (FLAG_S | FLAG_X | FLAG_Y)));
      if (repeat && b_ != 0) {
        idle(5);
        pc_ = static_cast<std::uint16_t>(pc_ - 2);
      }
      break;
    }
    case 0xA3: case 0xAB: case 0xB3: case 0xBB: {
      // OUTI/OUTD/OTIR/OTDR：端口不接，写丢弃。
      const bool increment = (op & 8U) == 0;
      const bool repeat = (op & 0x10U) != 0;
      idle(1);
      static_cast<void>(rd(hl()));
      idle(4);  // 端口写（不接，丢弃）
      --b_;
      setHL(static_cast<std::uint16_t>(hl() + (increment ? 1 : -1)));
      f_ = static_cast<std::uint8_t>(FLAG_N | (b_ == 0 ? FLAG_Z : 0) | (b_ & (FLAG_S | FLAG_X | FLAG_Y)));
      if (repeat && b_ != 0) {
        idle(5);
        pc_ = static_cast<std::uint16_t>(pc_ - 2);
      }
      break;
    }
    default:
      // 未文档化的 ED 空操作，按 NOP 处理。
      break;
  }
}

}  // namespace ember::logic::hardware