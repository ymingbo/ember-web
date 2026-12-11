/*
 * ------------------------------------------------------------------------
 * 名称：mmc1.hpp
 * 说明：MMC1 芯片（实现 MapperCircuit 契约）：
 *       mapper 电路（可装在卡带上，也可在学习机主板上），
 *       $8000-$FFFF 的串行写入寄存器、程序页与图案页的页号、镜像位；不含存储。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：寄存器：连续 5 次写入每次送入一位（低位在先）
 *       攒满一个移位寄存器，第 5 次写入按地址位 14-13 提交给 $8000 控制、
 *       $A000 图案页 0、$C000 图案页 1、$E000 程序页四个寄存器之一；
 *       写入值位 7 为 1 时清空移位寄存器并把控制寄存器的位 3、
 *       2 置 1（16K 模式、$C000 固定最后一页）；
 *       相邻两个 CPU 周期的写入只认第一次（读改写指令先写回原值再写新值，
 *       两次都算会让移位寄存器多移一位）；
 *       控制寄存器：位 1-0 镜像（0 单屏 0、1 单屏 1、2 垂直、3 水平），
 *       位 3-2 程序模式（0、1 是 32K，2 是 $8000 固定第一页、$C000 可选，3 是 $8000 可选、
 *       $C000 固定最后一页），位 4 图案模式（0 是一个 8K，1 是两个 4K）；
 *       页号：程序页寄存器 5 位都是页号，单位随模式而变（32K 模式 32K，
 *       16K 模式 16K）；固定的最后一页是 setLastProgramBank 给的 16K 页号（默认 15）；
 *       图案页是 1K 一页，8K 模式取图案页 0 的位 4-1（偶数 4K）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "contracts/hardware/clock.hpp"
#include "contracts/hardware/mapper-circuit.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::logic::hardware::mapper_chips {

/** MMC1 芯片（不含存储）。 */
class Mmc1 final : public contracts::hardware::MapperCircuit {
 public:
  /**
   * @param clock 主时钟：判断两次写入是不是相邻的两个 CPU 周期，必须活到本对象销毁。
   * @param cycleTicks 一个 CPU 周期占的主时钟周期数，必须大于 0。
   */
  Mmc1(const contracts::hardware::Clock& clock, contracts::hardware::MasterTime cycleTicks);

  /** 上电：移位寄存器清空，控制寄存器为 $0C，其余寄存器清零。 */
  void reset() override;

  /** 对 $8000-$FFFF 的写入。 */
  void writeRegister(std::uint16_t address, std::uint8_t value) override;

  /** 程序页：16K 模式 16K，32K 模式 32K；图案页 1K。 */
  [[nodiscard]] std::size_t bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const override;

  /** 按存储空间给页号，单位是 bankSize；图案页是 1K 页号。 */
  [[nodiscard]] unsigned bank(contracts::hardware::BankSpace space, std::uint16_t address) const override;

  /** 名称表镜像：控制寄存器的位 1-0。 */
  [[nodiscard]] std::optional<contracts::hardware::CircuitMirroring> mirroring() const override;

  /** 内部状态：control、chr0、chr1、prg、shift、shiftCount。 */
  [[nodiscard]] std::vector<contracts::hardware::CircuitStateField> state() const override;

  /** 固定页的页号：最后一个 16K 页（程序存储不是 256K 时由板子给）；不随 reset 改变。 */
  void setLastProgramBank(unsigned lastBank) { lastProgramBank_ = lastBank; }

  /** 自上次取走之后控制寄存器被提交过（镜像位在这时才重新给出）：返回 true 并清除标志。 */
  bool takeControlWrite() {
    const bool written = controlWritten_;
    controlWritten_ = false;
    return written;
  }
  /** 图案页是两个 4K（控制寄存器位 4）。 */
  [[nodiscard]] bool characterFourK() const { return (control_ & 0x10U) != 0; }

  /** 存档：移位寄存器、各寄存器与上次写入的时刻；固定页号由装配决定，不存。 */
  void saveState(contracts::hardware::StateWriter& out) const override {
    out.section(contracts::hardware::stateTag("MMC1"));
    out.u8(shift_);
    out.u8(count_);
    out.u8(control_);
    out.u8(chr0_);
    out.u8(chr1_);
    out.u8(prg_);
    out.boolean(controlWritten_);
    out.i64(lastWriteTime_);
  }

  void loadState(contracts::hardware::StateReader& in) override {
    in.section(contracts::hardware::stateTag("MMC1"));
    shift_ = in.u8();
    count_ = in.u8();
    control_ = in.u8();
    chr0_ = in.u8();
    chr1_ = in.u8();
    prg_ = in.u8();
    controlWritten_ = in.boolean();
    lastWriteTime_ = in.i64();
  }

 private:
  const contracts::hardware::Clock& clock_;
  contracts::hardware::MasterTime cycleTicks_;
  unsigned lastProgramBank_{15};
  std::uint8_t shift_{0};
  std::uint8_t count_{0};
  std::uint8_t control_{0x0C};
  std::uint8_t chr0_{0};
  std::uint8_t chr1_{0};
  std::uint8_t prg_{0};
  bool controlWritten_{false};
  contracts::hardware::MasterTime lastWriteTime_{-1};
};

}  // namespace ember::logic::hardware::mapper_chips
