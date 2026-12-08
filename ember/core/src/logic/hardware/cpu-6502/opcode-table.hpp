/*
 * ------------------------------------------------------------------------
 * 名称：opcode-table.hpp
 * 说明：经典 FC 的 6502 操作码表：256 个操作码各自的操作与寻址方式，只在 cpu-6502 模块内部使用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：NMOS 表（OPCODES）256 个操作码全部实现：官方指令，非官方指令（LAX、SAX、DCP、ISB、SLO、RLA、SRE、RRA、
 *       ANC、ALR、ARR、XAA、AXS、SHA、SHX、SHY、TAS、LAS 与各种 NOP 变体、$EB 的 SBC），
 *       $AB 的 LAX 立即数（A 与 X 都取立即数，学习机的引导程序用到它），以及 12 个 KIL（停机，只能复位解除）。
 *       十进制模式由 CPU 核按设置决定。
 *       CMOS 表（CMOS_OPCODES）是 65C02：在 NMOS 的官方指令上增加 BRA、PHX、PHY、PLX、PLY、STZ、TRB、TSB、
 *       INC A、DEC A、BIT 的立即数与 zp,X 与 abs,X 寻址、八条 ALU 指令与 STA 的 (zp) 寻址、JMP (abs,X)；
 *       NMOS 的非官方操作码全部是空操作：$x2 是两字节两周期，$x3、$x7、$xB、$xF 与 $EB 是一字节一周期（Skip），
 *       $DC、$FC 是三字节四周期（读一个绝对地址），$5C 是三字节八周期（AbsoluteSlow）；
 *       Rockwell 的位指令（RMB、SMB、BBR、BBS）与 WAI、STP 不实现，按一字节空操作处理。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>

namespace ember::logic::hardware {

/** 操作。 */
enum class Op : std::uint8_t {
  Adc, And, Asl, Bcc, Bcs, Beq, Bit, Bmi, Bne, Bpl, Brk, Bvc, Bvs, Clc, Cld, Cli, Clv, Cmp, Cpx, Cpy, Dec, Dex, Dey, Eor, Inc, Inx, Iny, Jmp, Jsr,
  Lda, Ldx, Ldy, Lsr, Nop, Ora, Pha, Php, Pla, Plp, Rol, Ror, Rti, Rts, Sbc, Sec, Sed, Sei, Sta, Stx, Sty, Tax, Tay, Tsx, Txa, Txs, Tya,
  // 非官方
  Lax, Sax, Dcp, Isb, Slo, Rla, Sre, Rra, Anc, Alr, Arr, Xaa, Axs, Sha, Shx, Shy, Tas, Las,
  /** 停机：总线不再访问，只能复位解除。 */
  Kil,
  // 65C02 新增：BIT 立即数只改 Z 标志
  Bra, Phx, Phy, Plx, Ply, Stz, Trb, Tsb, BitImm
};

/**
 * 寻址方式。ZeroPageIndirect 与 AbsoluteXIndirect 只有 65C02 有；
 * Skip 是只取操作码、不再访问总线的一字节一周期空操作；
 * AbsoluteSlow 只有 65C02 的 $5C 用：取两字节地址后再读五次，共八周期。
 */
enum class Mode : std::uint8_t {
  Implied, Accumulator, Immediate, ZeroPage, ZeroPageX, ZeroPageY, Absolute, AbsoluteX, AbsoluteY, IndirectX, IndirectY, Indirect, Relative, ZeroPageIndirect, AbsoluteXIndirect, Skip, AbsoluteSlow
};

/** 一个操作码的操作与寻址方式。 */
struct OpcodeInfo {
  Op op;
  Mode mode;
};

namespace detail {

/** 生成 256 项操作码表，按操作码的高四位分行，每行 16 项。 */
constexpr std::array<OpcodeInfo, 256> makeOpcodeTable() {
  using enum Op;
  using enum Mode;
  return {{
      // $00
      {Brk, Implied}, {Ora, IndirectX}, {Kil, Implied}, {Slo, IndirectX}, {Nop, ZeroPage}, {Ora, ZeroPage}, {Asl, ZeroPage}, {Slo, ZeroPage},
      {Php, Implied}, {Ora, Immediate}, {Asl, Accumulator}, {Anc, Immediate}, {Nop, Absolute}, {Ora, Absolute}, {Asl, Absolute}, {Slo, Absolute},
      // $10
      {Bpl, Relative}, {Ora, IndirectY}, {Kil, Implied}, {Slo, IndirectY}, {Nop, ZeroPageX}, {Ora, ZeroPageX}, {Asl, ZeroPageX}, {Slo, ZeroPageX},
      {Clc, Implied}, {Ora, AbsoluteY}, {Nop, Implied}, {Slo, AbsoluteY}, {Nop, AbsoluteX}, {Ora, AbsoluteX}, {Asl, AbsoluteX}, {Slo, AbsoluteX},
      // $20
      {Jsr, Absolute}, {And, IndirectX}, {Kil, Implied}, {Rla, IndirectX}, {Bit, ZeroPage}, {And, ZeroPage}, {Rol, ZeroPage}, {Rla, ZeroPage},
      {Plp, Implied}, {And, Immediate}, {Rol, Accumulator}, {Anc, Immediate}, {Bit, Absolute}, {And, Absolute}, {Rol, Absolute}, {Rla, Absolute},
      // $30
      {Bmi, Relative}, {And, IndirectY}, {Kil, Implied}, {Rla, IndirectY}, {Nop, ZeroPageX}, {And, ZeroPageX}, {Rol, ZeroPageX}, {Rla, ZeroPageX},
      {Sec, Implied}, {And, AbsoluteY}, {Nop, Implied}, {Rla, AbsoluteY}, {Nop, AbsoluteX}, {And, AbsoluteX}, {Rol, AbsoluteX}, {Rla, AbsoluteX},
      // $40
      {Rti, Implied}, {Eor, IndirectX}, {Kil, Implied}, {Sre, IndirectX}, {Nop, ZeroPage}, {Eor, ZeroPage}, {Lsr, ZeroPage}, {Sre, ZeroPage},
      {Pha, Implied}, {Eor, Immediate}, {Lsr, Accumulator}, {Alr, Immediate}, {Jmp, Absolute}, {Eor, Absolute}, {Lsr, Absolute}, {Sre, Absolute},
      // $50
      {Bvc, Relative}, {Eor, IndirectY}, {Kil, Implied}, {Sre, IndirectY}, {Nop, ZeroPageX}, {Eor, ZeroPageX}, {Lsr, ZeroPageX}, {Sre, ZeroPageX},
      {Cli, Implied}, {Eor, AbsoluteY}, {Nop, Implied}, {Sre, AbsoluteY}, {Nop, AbsoluteX}, {Eor, AbsoluteX}, {Lsr, AbsoluteX}, {Sre, AbsoluteX},
      // $60
      {Rts, Implied}, {Adc, IndirectX}, {Kil, Implied}, {Rra, IndirectX}, {Nop, ZeroPage}, {Adc, ZeroPage}, {Ror, ZeroPage}, {Rra, ZeroPage},
      {Pla, Implied}, {Adc, Immediate}, {Ror, Accumulator}, {Arr, Immediate}, {Jmp, Indirect}, {Adc, Absolute}, {Ror, Absolute}, {Rra, Absolute},
      // $70
      {Bvs, Relative}, {Adc, IndirectY}, {Kil, Implied}, {Rra, IndirectY}, {Nop, ZeroPageX}, {Adc, ZeroPageX}, {Ror, ZeroPageX}, {Rra, ZeroPageX},
      {Sei, Implied}, {Adc, AbsoluteY}, {Nop, Implied}, {Rra, AbsoluteY}, {Nop, AbsoluteX}, {Adc, AbsoluteX}, {Ror, AbsoluteX}, {Rra, AbsoluteX},
      // $80
      {Nop, Immediate}, {Sta, IndirectX}, {Nop, Immediate}, {Sax, IndirectX}, {Sty, ZeroPage}, {Sta, ZeroPage}, {Stx, ZeroPage}, {Sax, ZeroPage},
      {Dey, Implied}, {Nop, Immediate}, {Txa, Implied}, {Xaa, Immediate}, {Sty, Absolute}, {Sta, Absolute}, {Stx, Absolute}, {Sax, Absolute},
      // $90
      {Bcc, Relative}, {Sta, IndirectY}, {Kil, Implied}, {Sha, IndirectY}, {Sty, ZeroPageX}, {Sta, ZeroPageX}, {Stx, ZeroPageY}, {Sax, ZeroPageY},
      {Tya, Implied}, {Sta, AbsoluteY}, {Txs, Implied}, {Tas, AbsoluteY}, {Shy, AbsoluteX}, {Sta, AbsoluteX}, {Shx, AbsoluteY}, {Sha, AbsoluteY},
      // $A0
      {Ldy, Immediate}, {Lda, IndirectX}, {Ldx, Immediate}, {Lax, IndirectX}, {Ldy, ZeroPage}, {Lda, ZeroPage}, {Ldx, ZeroPage}, {Lax, ZeroPage},
      {Tay, Implied}, {Lda, Immediate}, {Tax, Implied}, {Lax, Immediate}, {Ldy, Absolute}, {Lda, Absolute}, {Ldx, Absolute}, {Lax, Absolute},
      // $B0
      {Bcs, Relative}, {Lda, IndirectY}, {Kil, Implied}, {Lax, IndirectY}, {Ldy, ZeroPageX}, {Lda, ZeroPageX}, {Ldx, ZeroPageY}, {Lax, ZeroPageY},
      {Clv, Implied}, {Lda, AbsoluteY}, {Tsx, Implied}, {Las, AbsoluteY}, {Ldy, AbsoluteX}, {Lda, AbsoluteX}, {Ldx, AbsoluteY}, {Lax, AbsoluteY},
      // $C0
      {Cpy, Immediate}, {Cmp, IndirectX}, {Nop, Immediate}, {Dcp, IndirectX}, {Cpy, ZeroPage}, {Cmp, ZeroPage}, {Dec, ZeroPage}, {Dcp, ZeroPage},
      {Iny, Implied}, {Cmp, Immediate}, {Dex, Implied}, {Axs, Immediate}, {Cpy, Absolute}, {Cmp, Absolute}, {Dec, Absolute}, {Dcp, Absolute},
      // $D0
      {Bne, Relative}, {Cmp, IndirectY}, {Kil, Implied}, {Dcp, IndirectY}, {Nop, ZeroPageX}, {Cmp, ZeroPageX}, {Dec, ZeroPageX}, {Dcp, ZeroPageX},
      {Cld, Implied}, {Cmp, AbsoluteY}, {Nop, Implied}, {Dcp, AbsoluteY}, {Nop, AbsoluteX}, {Cmp, AbsoluteX}, {Dec, AbsoluteX}, {Dcp, AbsoluteX},
      // $E0
      {Cpx, Immediate}, {Sbc, IndirectX}, {Nop, Immediate}, {Isb, IndirectX}, {Cpx, ZeroPage}, {Sbc, ZeroPage}, {Inc, ZeroPage}, {Isb, ZeroPage},
      {Inx, Implied}, {Sbc, Immediate}, {Nop, Implied}, {Sbc, Immediate}, {Cpx, Absolute}, {Sbc, Absolute}, {Inc, Absolute}, {Isb, Absolute},
      // $F0
      {Beq, Relative}, {Sbc, IndirectY}, {Kil, Implied}, {Isb, IndirectY}, {Nop, ZeroPageX}, {Sbc, ZeroPageX}, {Inc, ZeroPageX}, {Isb, ZeroPageX},
      {Sed, Implied}, {Sbc, AbsoluteY}, {Nop, Implied}, {Isb, AbsoluteY}, {Nop, AbsoluteX}, {Sbc, AbsoluteX}, {Inc, AbsoluteX}, {Isb, AbsoluteX},
  }};
}

/** 是不是 NMOS 的非官方操作（65C02 里这些操作码都是空操作）。 */
constexpr bool isUnofficial(Op op) {
  switch (op) {
    case Op::Lax: case Op::Sax: case Op::Dcp: case Op::Isb: case Op::Slo: case Op::Rla: case Op::Sre: case Op::Rra: case Op::Anc: case Op::Alr: case Op::Arr: case Op::Xaa:
    case Op::Axs: case Op::Sha: case Op::Shx: case Op::Shy: case Op::Tas: case Op::Las: case Op::Kil:
      return true;
    default:
      return false;
  }
}

/** 生成 65C02 的操作码表：以 NMOS 表为底，非官方操作码改成空操作，再覆盖 65C02 新增与改变的操作码。 */
constexpr std::array<OpcodeInfo, 256> makeCmosOpcodeTable() {
  using enum Op;
  using enum Mode;
  std::array<OpcodeInfo, 256> table = makeOpcodeTable();
  for (std::size_t code = 0; code < table.size(); ++code) {
    if (!isUnofficial(table[code].op) && code != 0xEB) continue;
    table[code] = (code & 0x0F) == 0x02 ? OpcodeInfo{Nop, Immediate} : OpcodeInfo{Nop, Skip};
  }
  table[0x04] = {Tsb, ZeroPage};
  table[0x0C] = {Tsb, Absolute};
  table[0x14] = {Trb, ZeroPage};
  table[0x1C] = {Trb, Absolute};
  table[0x1A] = {Inc, Accumulator};
  table[0x3A] = {Dec, Accumulator};
  table[0x34] = {Bit, ZeroPageX};
  table[0x3C] = {Bit, AbsoluteX};
  table[0x89] = {BitImm, Immediate};
  table[0x5A] = {Phy, Implied};
  table[0x7A] = {Ply, Implied};
  table[0xDA] = {Phx, Implied};
  table[0xFA] = {Plx, Implied};
  table[0x64] = {Stz, ZeroPage};
  table[0x74] = {Stz, ZeroPageX};
  table[0x9C] = {Stz, Absolute};
  table[0x9E] = {Stz, AbsoluteX};
  table[0x7C] = {Jmp, AbsoluteXIndirect};
  table[0x80] = {Bra, Relative};
  table[0x12] = {Ora, ZeroPageIndirect};
  table[0x32] = {And, ZeroPageIndirect};
  table[0x52] = {Eor, ZeroPageIndirect};
  table[0x72] = {Adc, ZeroPageIndirect};
  table[0x92] = {Sta, ZeroPageIndirect};
  table[0xB2] = {Lda, ZeroPageIndirect};
  table[0xD2] = {Cmp, ZeroPageIndirect};
  table[0xF2] = {Sbc, ZeroPageIndirect};
  table[0x5C] = {Nop, AbsoluteSlow};
  table[0xDC] = {Nop, Absolute};
  table[0xFC] = {Nop, Absolute};
  return table;
}

}  // namespace detail

/** NMOS 6502 的操作码表，下标是操作码。 */
inline constexpr std::array<OpcodeInfo, 256> OPCODES = detail::makeOpcodeTable();

/** 65C02 的操作码表，下标是操作码。 */
inline constexpr std::array<OpcodeInfo, 256> CMOS_OPCODES = detail::makeCmosOpcodeTable();

}  // namespace ember::logic::hardware
