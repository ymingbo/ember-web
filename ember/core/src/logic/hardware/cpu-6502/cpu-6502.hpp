/*
 * ------------------------------------------------------------------------
 * 名称：cpu-6502.hpp
 * 说明：6502 CPU 核：全部官方指令与非官方指令（含 KIL 停机，只能复位解除），周期精确；
 *       十进制模式默认关闭（2A03 没有），主机型号用的是完整的 6502 时调用 setDecimalMode 打开；
 *       setCmos(true) 切换成 65C02（新增指令、非官方操作码变空操作与若干时序和标志的差别，见 opcode-table.hpp）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：每个总线周期（含空读、假写）都经 CpuBus 完成并推进主时钟，总线访问发生在周期的中点；
 *       NMI 与 IRQ 在每个周期结束时采样，用倒数第二个周期的结果决定指令结束后是否响应；RDY 有效时在读周期暂停。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <functional>
#include <utility>

#include "contracts/hardware/clock.hpp"
#include "contracts/hardware/cpu-bus.hpp"
#include "contracts/hardware/cpu.hpp"
#include "contracts/hardware/irq-line.hpp"
#include "contracts/hardware/rdy-line.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "logic/hardware/cpu-6502/opcode-table.hpp"

namespace ember::logic::hardware {

/** 6502 CPU 核。 */
class Cpu6502 final : public contracts::hardware::Cpu {
 public:
  /**
   * @param bus CPU 总线，必须活到本对象销毁。
   * @param clock 主时钟，CPU 每个周期推进它。
   * @param domain CPU 的时钟域，每个 CPU 周期占的主时钟周期数必须大于 0。
   * @param irq IRQ 线。
   * @param nmi NMI 线。
   * @param rdy RDY 线。
   */
  Cpu6502(contracts::hardware::CpuBus& bus, contracts::hardware::Clock& clock, contracts::hardware::ClockDomain domain, contracts::hardware::IrqLine& irq, contracts::hardware::IrqLine& nmi, contracts::hardware::RdyLine& rdy);

  void reset(bool power) override;

  std::uint32_t run(std::uint32_t cycles) override;

  [[nodiscard]] contracts::hardware::CpuRegisters registers() const override;

  void setRegisters(const contracts::hardware::CpuRegisters& registers) override;

  /** 调试用：设置中断通知（传空指针取消）；不拥有观察者。 */
  void setInterruptObserver(contracts::hardware::InterruptObserver* observer) { observer_ = observer; }

  /** 调试用：设置调用与返回的通知（传空指针取消）；不拥有观察者。 */
  void setCallObserver(contracts::hardware::CallObserver* observer) { callObserver_ = observer; }

  /**
   * 打开或关闭十进制模式：打开后状态寄存器的 D 位为 1 时，
   * ADC 与 SBC 按 BCD 运算（NMOS 6502 的标志规则）；默认关闭。
   */
  void setDecimalMode(bool enabled) { decimalMode_ = enabled; }

  /**
   * 设置 $AB（LXA #imm）用的常数：A 与 X 取 (A | 常数) & 立即数，随芯片而不同；
   * 默认 $FF，结果就是立即数本身。
   */
  void setLxaMagic(std::uint8_t magic) { lxaMagic_ = magic; }

  /**
   * 切换成 65C02 或回到 NMOS 6502（默认）：65C02 用 CMOS 操作码表，
   * 中断与复位清 D 标志，JMP (abs) 没有跨页缺陷，读改写指令的假写变成一次空读，
   * ASL、LSR、ROL、ROR 的 abs,X 不跨页时少一个周期，十进制 ADC 与 SBC 多一个周期且 N、Z 取十进制结果。
   * 应在复位之前设置。
   */
  void setCmos(bool enabled) {
    cmos_ = enabled;
    opcodes_ = enabled ? &CMOS_OPCODES : &OPCODES;
  }

  /**
   * 设置逐周期时长的提供者（每个总线周期开始时调一次，返回这个周期占的主时钟周期数）。
   * 苹果类机型用它实现每行末尾的拉长周期；传空函数恢复按时钟域固定分频。
   */
  void setCycleTicks(std::function<contracts::hardware::MasterTime()> provider) { cycleTicks_ = std::move(provider); }

  /**
   * 设置让出条件：每条指令执行前检查，成立时 run 提前返回（协处理卡接管总线时用）；
   * 传空函数取消。
   */
  void setYield(std::function<bool()> predicate) { yield_ = std::move(predicate); }

  /** 存档：寄存器、周期数、停机状态与中断采样；十进制模式、操作码表等配置由装配决定，不存。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("CPU_"));
    out.u16(pc_);
    out.u8(a_);
    out.u8(x_);
    out.u8(y_);
    out.u8(sp_);
    out.u8(status_);
    out.u64(cycles_);
    out.boolean(jammed_);
    out.boolean(nmiLevel_);
    out.boolean(needNmi_);
    out.boolean(prevNeedNmi_);
    out.boolean(runIrq_);
    out.boolean(prevRunIrq_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("CPU_"));
    pc_ = in.u16();
    a_ = in.u8();
    x_ = in.u8();
    y_ = in.u8();
    sp_ = in.u8();
    status_ = in.u8();
    cycles_ = in.u64();
    jammed_ = in.boolean();
    nmiLevel_ = in.boolean();
    needNmi_ = in.boolean();
    prevNeedNmi_ = in.boolean();
    runIrq_ = in.boolean();
    prevRunIrq_ = in.boolean();
  }

 private:
  /** 内存操作的访问方式：决定带索引的寻址是否一定做一次修正前的空读。 */
  enum class Access : std::uint8_t { Read, Write, Modify };

  // 总线周期
  /** 这个周期占的主时钟周期数：有提供者时问它，否则按时钟域。 */
  [[nodiscard]] contracts::hardware::MasterTime cycleTicks() const { return cycleTicks_ ? cycleTicks_() : domain_.ticksPerCycle; }
  std::uint8_t readCycle(std::uint16_t address);
  void writeCycle(std::uint16_t address, std::uint8_t value);
  void stallWhileHalted();
  void finishCycle();
  std::uint8_t fetch();
  void push(std::uint8_t value);
  std::uint8_t pull();

  // 指令与中断
  void executeInstruction();
  void interrupt(bool software);
  std::uint16_t effectiveAddress(Mode mode, Access access);
  std::uint16_t indexedAddress(std::uint16_t base, std::uint8_t index, Access access);
  /** SHA/SHX/SHY/TAS：存入值与基址高字节加一相与；跨页时目标地址高字节变成存入值。 */
  void storeUnstable(Op op, Mode mode);
  void executeImplied(Op op);
  void executeRead(Op op, std::uint8_t value);
  std::uint8_t storeValue(Op op) const;
  std::uint8_t modifyValue(Op op, std::uint8_t value);
  void jsr();
  void rts();
  void rti();
  void jmp(Mode mode);
  void branch(bool taken);

  // 标志与运算
  [[nodiscard]] bool flag(std::uint8_t mask) const { return (status_ & mask) != 0; }
  void setFlag(std::uint8_t mask, bool on);
  void setZeroNegative(std::uint8_t value);
  void addWithCarry(std::uint8_t value);
  /** ADC：十进制模式打开且 D 位为 1 时按 BCD 相加，否则同 addWithCarry。 */
  void adc(std::uint8_t value);
  /** SBC：十进制模式打开且 D 位为 1 时按 BCD 相减，否则按补码相加。 */
  void sbc(std::uint8_t value);
  /** 65C02 的十进制 ADC：结果按十进制修正，N、Z 取修正后的结果，V 取修正高半字节之前的符号结果。 */
  void adcCmosDecimal(std::uint8_t value);
  /** 65C02 的十进制 SBC：C、V 取二进制相减的结果，累加器与 N、Z 取十进制结果。 */
  void sbcCmosDecimal(std::uint8_t value);
  /** ARR：AND 后 ROR，C 取结果位 6、V 取位 6 异或位 5；十进制模式另按 NMOS 规则修正。 */
  void arr(std::uint8_t value);
  void compare(std::uint8_t reg, std::uint8_t value);
  std::uint8_t shiftLeft(std::uint8_t value);
  std::uint8_t shiftRight(std::uint8_t value);
  std::uint8_t rotateLeft(std::uint8_t value);
  std::uint8_t rotateRight(std::uint8_t value);

  contracts::hardware::CpuBus& bus_;
  contracts::hardware::Clock& clock_;
  contracts::hardware::ClockDomain domain_;
  contracts::hardware::IrqLine& irq_;
  contracts::hardware::IrqLine& nmi_;
  contracts::hardware::RdyLine& rdy_;

  std::uint16_t pc_{0};
  std::uint8_t a_{0};
  std::uint8_t x_{0};
  std::uint8_t y_{0};
  std::uint8_t sp_{0};
  /** 状态寄存器，只保存 C、Z、I、D、V、N 六位。 */
  std::uint8_t status_{0};
  std::uint64_t cycles_{0};
  bool decimalMode_{false};
  /** $AB（LXA #imm）用的常数。 */
  std::uint8_t lxaMagic_{0xFF};
  /** 是 65C02 而不是 NMOS 6502。 */
  bool cmos_{false};
  /** 当前用的操作码表。 */
  const std::array<OpcodeInfo, 256>* opcodes_{&OPCODES};
  /** KIL 停机：不再访问总线，时钟照常走，复位解除。 */
  bool jammed_{false};
  /** 逐周期时长的提供者，空时按时钟域固定分频。 */
  std::function<contracts::hardware::MasterTime()> cycleTicks_;
  /** 让出条件，空时不让出。 */
  std::function<bool()> yield_;

  // 中断采样：每个周期结束时更新，“prev”是上一个周期结束时的值。
  contracts::hardware::InterruptObserver* observer_{nullptr};
  contracts::hardware::CallObserver* callObserver_{nullptr};
  bool nmiLevel_{false};
  bool needNmi_{false};
  bool prevNeedNmi_{false};
  bool runIrq_{false};
  bool prevRunIrq_{false};
};

}  // namespace ember::logic::hardware
