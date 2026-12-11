/*
 * ------------------------------------------------------------------------
 * 名称：cpu-z80.hpp
 * 说明：Z80 CPU 核：全部文档化指令，T 状态时序，标志含未文档化的位 3、位 5；
 *       访存经 Z80Bus（使用方换算地址并推进主时钟）；不接中断线，HALT 只能复位解除。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：IN 读 0、OUT 丢弃（卡不接端口）；WZ 内部寄存器按指令规则更新，
 *       BIT n,(HL) 的位 3、位 5 取自它的高字节。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <functional>

#include "contracts/hardware/cpu-z80.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::logic::hardware {

/** Z80 CPU 核。 */
class CpuZ80 final : public contracts::hardware::Z80Cpu {
 public:
  /**
   * @param bus Z80 总线，必须活到本对象销毁。
   */
  explicit CpuZ80(contracts::hardware::Z80Bus& bus);

  void reset() override;

  std::uint32_t run(std::uint32_t tstates) override;

  [[nodiscard]] contracts::hardware::Z80Registers registers() const override;

  /** 当前 PC，供让出条件轻量检查。 */
  [[nodiscard]] std::uint16_t pc() const { return pc_; }

  void setRegisters(const contracts::hardware::Z80Registers& regs) override;

  /**
   * 设置让出条件：每条指令执行前检查，成立时 run 提前返回（交给另一颗 CPU）；
   * 传空函数取消。
   */
  void setYield(std::function<bool()> predicate) { yield_ = std::move(predicate); }

  /**
   * 存档：全部寄存器（含影子寄存器、WZ、中断状态、
   * 前缀）与已用的 T 状态数；让出条件由装配决定，不存。
   */
  void saveState(contracts::hardware::StateWriter& out) const;

  /** 读档：读回 saveState 写出的状态；中断模式或前缀超出范围时抛 hardware.stateCorrupt。 */
  void loadState(contracts::hardware::StateReader& in);

 private:
  // 标志位
  static constexpr std::uint8_t FLAG_C = 0x01;
  static constexpr std::uint8_t FLAG_N = 0x02;
  static constexpr std::uint8_t FLAG_P = 0x04;
  static constexpr std::uint8_t FLAG_X = 0x08;
  static constexpr std::uint8_t FLAG_H = 0x10;
  static constexpr std::uint8_t FLAG_Y = 0x20;
  static constexpr std::uint8_t FLAG_Z = 0x40;
  static constexpr std::uint8_t FLAG_S = 0x80;

  // 总线周期
  /** 取指周期（M1）：4 个 T 状态，刷新计数器加一。 */
  std::uint8_t m1();
  /** 普通读：3 个 T 状态。 */
  std::uint8_t rd(std::uint16_t address);
  /** 普通写：3 个 T 状态。 */
  void wr(std::uint16_t address, std::uint8_t value);
  /** 取下一个指令字节（不是 M1）：3 个 T 状态。 */
  std::uint8_t nextByte();
  /** 取下一个指令字（低字节在前），WZ 置为该字。 */
  std::uint16_t nextWord();
  void idle(unsigned tstates) {
    bus_.idle(tstates);
    cycles_ += tstates;
  }
  void bumpR() { r_ = static_cast<std::uint8_t>((r_ & 0x80U) | ((r_ + 1) & 0x7FU)); }

  // 寄存器对
  [[nodiscard]] std::uint16_t af() const { return static_cast<std::uint16_t>((a_ << 8) | f_); }
  [[nodiscard]] std::uint16_t bc() const { return static_cast<std::uint16_t>((b_ << 8) | c_); }
  [[nodiscard]] std::uint16_t de() const { return static_cast<std::uint16_t>((d_ << 8) | e_); }
  [[nodiscard]] std::uint16_t hl() const { return static_cast<std::uint16_t>((h_ << 8) | l_); }
  void setAF(std::uint16_t v) { a_ = static_cast<std::uint8_t>(v >> 8); f_ = static_cast<std::uint8_t>(v); }
  void setBC(std::uint16_t v) { b_ = static_cast<std::uint8_t>(v >> 8); c_ = static_cast<std::uint8_t>(v); }
  void setDE(std::uint16_t v) { d_ = static_cast<std::uint8_t>(v >> 8); e_ = static_cast<std::uint8_t>(v); }
  void setHL(std::uint16_t v) { h_ = static_cast<std::uint8_t>(v >> 8); l_ = static_cast<std::uint8_t>(v); }
  /** 当前前缀下参与运算的“HL”：DD/FD 前缀时是 IX/IY。 */
  [[nodiscard]] std::uint16_t xy() const;
  void setXY(std::uint16_t v);
  /** 按 3 位编码取字节寄存器；idx 6 是 (HL)，由调用方处理。 */
  [[nodiscard]] std::uint8_t reg8(unsigned idx) const;
  void setReg8(unsigned idx, std::uint8_t value);

  // 标志与运算
  [[nodiscard]] static bool parity(std::uint8_t value);
  /** S、Z、位 3、位 5 取自结果，其余位保留。 */
  void setSZXY(std::uint8_t value);
  void add8(std::uint8_t value, bool withCarry);
  void sub8(std::uint8_t value, bool withCarry, bool compareOnly);
  void and8(std::uint8_t value);
  void or8(std::uint8_t value);
  void xor8(std::uint8_t value);
  void inc8(std::uint8_t value);
  void dec8(std::uint8_t value);
  /** CB 页的移位与循环移位，返回结果。 */
  std::uint8_t rotate(unsigned op, std::uint8_t value);
  void daa();
  void addHL(std::uint16_t value);
  void adcHL(std::uint16_t value);
  void sbcHL(std::uint16_t value);
  void addXY(std::uint16_t value);

  // 栈
  void push(std::uint16_t value);
  std::uint16_t pop();

  // 指令页
  void step();
  void executeCB();
  void executeED();
  /** DD CB / FD CB：偏移已取，操作码已取。 */
  void executeIndexedCB(std::uint16_t address, std::uint8_t op);
  /** 主页面：0x40-0xBF 的 LD 与 ALU 按位段译码，其余走开关。 */
  void executeMain(std::uint8_t op);

  contracts::hardware::Z80Bus& bus_;
  std::function<bool()> yield_;

  std::uint16_t pc_{0};
  std::uint16_t sp_{0xFFFF};
  std::uint16_t ix_{0xFFFF};
  std::uint16_t iy_{0xFFFF};
  /** 内部地址暂存寄存器（未文档化），BIT n,(HL) 的位 3、位 5 取自它的高字节。 */
  std::uint16_t wz_{0};
  std::uint8_t a_{0xFF};
  std::uint8_t f_{0xFF};
  std::uint8_t b_{0xFF};
  std::uint8_t c_{0xFF};
  std::uint8_t d_{0xFF};
  std::uint8_t e_{0xFF};
  std::uint8_t h_{0xFF};
  std::uint8_t l_{0xFF};
  std::uint8_t a2_{0xFF};
  std::uint8_t f2_{0xFF};
  std::uint8_t b2_{0xFF};
  std::uint8_t c2_{0xFF};
  std::uint8_t d2_{0xFF};
  std::uint8_t e2_{0xFF};
  std::uint8_t h2_{0xFF};
  std::uint8_t l2_{0xFF};
  std::uint8_t i_{0};
  std::uint8_t r_{0};
  bool iff1_{false};
  bool iff2_{false};
  std::uint8_t im_{0};
  bool halted_{false};
  std::uint64_t cycles_{0};
  /** 当前指令的前缀（0、0xDD、0xFD），只影响“HL”的指向。 */
  std::uint8_t prefix_{0};
};

}  // namespace ember::logic::hardware