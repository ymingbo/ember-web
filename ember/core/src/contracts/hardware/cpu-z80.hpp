/*
 * ------------------------------------------------------------------------
 * 名称：cpu-z80.hpp
 * 说明：硬件契约：Z80 CPU 与它的总线。复位、按 T 状态数运行、读取寄存器；
 *       访存经 Z80Bus，由使用方换算地址并推进主时钟。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：Z80 用在苹果类机型的协处理卡上，与 6502 共用一条系统总线；
 *       卡不接中断线，核不采样中断；IN/OUT 不访问端口（读 0、写丢弃）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>

namespace ember::contracts::hardware {

/** Z80 寄存器组，供测试与调试读取；字节寄存器按高低字节拆开存放。 */
struct Z80Registers {
  std::uint16_t pc{0};
  std::uint16_t sp{0xFFFF};
  std::uint8_t a{0xFF};
  std::uint8_t f{0xFF};
  std::uint8_t b{0xFF};
  std::uint8_t c{0xFF};
  std::uint8_t d{0xFF};
  std::uint8_t e{0xFF};
  std::uint8_t h{0xFF};
  std::uint8_t l{0xFF};
  /** 影子寄存器组（EXX/EX AF,AF' 交换）。 */
  std::uint8_t a2{0xFF};
  std::uint8_t f2{0xFF};
  std::uint8_t b2{0xFF};
  std::uint8_t c2{0xFF};
  std::uint8_t d2{0xFF};
  std::uint8_t e2{0xFF};
  std::uint8_t h2{0xFF};
  std::uint8_t l2{0xFF};
  std::uint16_t ix{0xFFFF};
  std::uint16_t iy{0xFFFF};
  /** 中断向量基址寄存器。 */
  std::uint8_t i{0};
  /** 刷新计数器（只记低 7 位，位 7 由 LD R,A 设置）。 */
  std::uint8_t r{0};
  /** 中断允许触发器。 */
  bool iff1{false};
  bool iff2{false};
  /** 中断模式（0、1、2）。 */
  std::uint8_t im{0};
  /** 是否停在 HALT（没有中断源，只能复位解除）。 */
  bool halted{false};
  /** 自上电以来的 T 状态数。 */
  std::uint64_t cycles{0};
};

/**
 * Z80 的总线：每次访问带着它占的 T 状态数，由使用方换算成主时钟推进；
 * 地址是 Z80 视角的 16 位地址，到系统总线的映射由使用方完成。
 */
class Z80Bus {
 public:
  virtual ~Z80Bus() = default;

  /**
   * 读一个字节。
   * @param address Z80 地址。
   * @param tstates 这次访问占的 T 状态数。
   */
  virtual std::uint8_t read(std::uint16_t address, unsigned tstates) = 0;

  /**
   * 写一个字节。
   * @param address Z80 地址。
   * @param value 写入值。
   * @param tstates 这次访问占的 T 状态数。
   */
  virtual void write(std::uint16_t address, std::uint8_t value, unsigned tstates) = 0;

  /**
   * 内部周期：不访问总线，只推进时间。
   * @param tstates T 状态数。
   */
  virtual void idle(unsigned tstates) = 0;
};

/** Z80 CPU 核。 */
class Z80Cpu {
 public:
  virtual ~Z80Cpu() = default;

  /** 复位：PC 与 I、R、中断触发器清零，SP 与其余寄存器置全 1。 */
  virtual void reset() = 0;

  /**
   * 运行至多用掉这么多 T 状态（指令不被打断，实际可能多几个）；
   * 使用方登记的让出条件成立时在指令边界提前返回。
   * @param tstates T 状态预算。
   * @return 实际用掉的 T 状态数。
   */
  virtual std::uint32_t run(std::uint32_t tstates) = 0;

  [[nodiscard]] virtual Z80Registers registers() const = 0;

  virtual void setRegisters(const Z80Registers& regs) = 0;
};

}  // namespace ember::contracts::hardware