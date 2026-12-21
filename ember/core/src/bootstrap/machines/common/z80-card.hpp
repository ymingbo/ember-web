/*
 * ------------------------------------------------------------------------
 * 名称：z80-card.hpp
 * 说明：苹果类机型的 Z80 协处理卡：6502 写槽 ROM 区（$CnXX）翻转活动 CPU，
 *       Z80 经地址映射共用系统总线与主时钟；卡不接中断线、没有槽 ROM。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：翻转是暂停/恢复，上电或复位后的第一次启用才复位 Z80；
 *       Z80 写映射后的本槽 $CnXX 即交回 6502。地址映射与主时钟换算见实现。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "bootstrap/machines/common/expansion-card.hpp"
#include "contracts/hardware/clock.hpp"
#include "contracts/hardware/cpu-bus.hpp"
#include "contracts/hardware/cpu-z80.hpp"
#include "contracts/hardware/slot-cards.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "logic/hardware/cpu-z80/cpu-z80.hpp"

namespace ember::bootstrap {

/** Z80 协处理卡，苹果类扩展槽共用；槽号由装配传入。 */
class Z80Card final : public ExpansionCard, public contracts::hardware::Z80Bus {
 public:
  /**
   * @param bus 系统 CPU 总线，必须活到本对象销毁。
   * @param clock 主时钟。
   * @param slot 槽号（1-7），卡占用 $CnXX 的写（n 为槽号）。
   * @param ticksPerTState 每个 Z80 T 状态占的主时钟拍数。
   */
  Z80Card(contracts::hardware::CpuBus& bus, contracts::hardware::Clock& clock, unsigned slot, contracts::hardware::MasterTime ticksPerTState);

  [[nodiscard]] std::string_view id() const override { return contracts::hardware::CARD_Z80; }

  /** 上电与复位：回到 6502 活动，下一次启用复位 Z80。 */
  void reset() override;

  /** 6502 或 Z80 写本槽 $CnXX：翻转活动 CPU。 */
  void toggle();

  /** 6502 写槽 ROM 区：翻转活动 CPU；卡没有槽 ROM，读不驱动数据线。 */
  void writeSlotRom(std::uint8_t offset, std::uint8_t value) override {
    static_cast<void>(offset);
    static_cast<void>(value);
    toggle();
  }

  /** Z80 是否正在活动（6502 挂起）。 */
  [[nodiscard]] bool z80Active() const { return active_; }

  /**
   * Z80 活动时推进机器：运行至多用掉这么多主时钟拍，交回控制权时提前返回。
   * @param budgetTicks 主时钟拍预算。
   * @return 实际用掉的主时钟拍数。
   */
  contracts::hardware::MasterTime runZ80(contracts::hardware::MasterTime budgetTicks);

  /** Z80 核，调试读写寄存器用。 */
  [[nodiscard]] logic::hardware::CpuZ80& core() { return z80_; }
  [[nodiscard]] const logic::hardware::CpuZ80& core() const { return z80_; }

  /**
   * 存档：哪颗 CPU 在活动、是否还要在下一次启用时复位 Z80，
   * 以及 Z80 核的全部寄存器；槽号与时钟换算由装配决定，不存。
   */
  void saveState(contracts::hardware::StateWriter& out) const override;

  /** 读档：读回 saveState 写出的状态。 */
  void loadState(contracts::hardware::StateReader& in) override;

  // Z80Bus：地址换算后走系统总线，并按 T 状态推进主时钟。
  std::uint8_t read(std::uint16_t address, unsigned tstates) override;
  void write(std::uint16_t address, std::uint8_t value, unsigned tstates) override;
  void idle(unsigned tstates) override;

 private:
  /** Z80 地址到 6502 地址的映射。 */
  [[nodiscard]] std::uint16_t translate(std::uint16_t address) const;
  /** 换算后的地址是否落在本槽的 $CnXX。 */
  [[nodiscard]] bool isOwnSlot(std::uint16_t address) const { return static_cast<unsigned>(address >> 8) == (0xC0U + slot_); }

  contracts::hardware::CpuBus& bus_;
  contracts::hardware::Clock& clock_;
  contracts::hardware::MasterTime ticksPerTState_;
  logic::hardware::CpuZ80 z80_;
  bool active_{false};
  bool firstBoot_{true};
};

}  // namespace ember::bootstrap