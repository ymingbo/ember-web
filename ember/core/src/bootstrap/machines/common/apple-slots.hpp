/*
 * ------------------------------------------------------------------------
 * 名称：apple-slots.hpp
 * 说明：苹果类扩展槽的槽位表：每个槽至多插一张扩展卡，按槽号把主板译出的地址交给槽里的卡，
 *       并按机型的装配环境造出内置卡、保存与恢复槽里插着的卡。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-13
 * 备注：苹果 II 类机型有槽 1-7，中华学习机只有槽 1；
 *       空槽没有响应；
 *       存档记录每个槽插的卡的标识，读档时与现在的槽位不同就按存档重新插卡（内置卡由本表造出）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "bootstrap/machines/common/expansion-card.hpp"
#include "contracts/hardware/clock.hpp"
#include "contracts/hardware/cpu-bus.hpp"
#include "contracts/hardware/machine-debugger.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/slot-cards.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "logic/hardware/disk2/disk2.hpp"

namespace ember::bootstrap {

class Z80Card;

/** 苹果 II 类机型默认的槽位：槽 1 打印机接口卡，槽 6 Disk II 接口卡。 */
[[nodiscard]] contracts::hardware::SlotCardConfig defaultAppleCards();

/** 中华学习机默认的槽位：槽 1 打印机接口卡。 */
[[nodiscard]] contracts::hardware::SlotCardConfig defaultCecCards();

/** 造内置卡需要的机型资源。 */
struct AppleCardContext {
  /** 系统 CPU 总线（Z80 卡经它访问存储）。 */
  contracts::hardware::CpuBus& bus;
  contracts::hardware::Clock& clock;
  /** 打印机接口卡接的并口。 */
  contracts::hardware::ParallelPort& parallel;
  /** 机型的 Disk II 控制器与引导 PROM；机型没有可插的 Disk II 接口卡时为空。 */
  logic::hardware::Disk2* disk{nullptr};
  const std::array<std::uint8_t, 256>* bootProm{nullptr};
  /** 机型是否可以插打印机接口卡。 */
  bool printer{true};
  /** 每个 Z80 T 状态占的主时钟拍数。 */
  contracts::hardware::MasterTime z80TicksPerTState{7};
};

/** 苹果类槽位表。 */
class AppleSlots final {
 public:
  /** 槽数的上限。 */
  static constexpr unsigned MAX_SLOTS = 7;

  /**
   * @param slotCount 机型的槽数（槽号 1 到 slotCount）。
   * @param context 造内置卡用的机型资源，里面的引用必须活到本对象销毁。
   */
  AppleSlots(unsigned slotCount, AppleCardContext context);

  /**
   * 按配置插卡（开机前调用一次）。
   * @throws shared::CoreError hardware.invalidArgument：槽号超出范围、一个槽插了两张卡、卡不认识或这个机型插不了。
   */
  void apply(const contracts::hardware::SlotCardConfig& config);

  [[nodiscard]] unsigned slotCount() const { return slotCount_; }

  /** 槽里的卡；空槽与超出范围的槽为空。 */
  [[nodiscard]] ExpansionCard* card(unsigned slot) const { return slot >= 1 && slot <= slotCount_ ? cards_[slot].get() : nullptr; }

  /** 设备选择区 $C0xx（reg 是地址的低 8 位）对应的槽里的卡；不是槽 1-7 的设备选择区或空槽为空。 */
  [[nodiscard]] ExpansionCard* deviceCard(std::uint8_t reg) const { return reg >= 0x90 ? card((reg >> 4U) - 8U) : nullptr; }

  /** 槽 ROM 区 $C100-$C7FF 对应的槽里的卡；空槽为空。 */
  [[nodiscard]] ExpansionCard* romCard(std::uint16_t address) const { return card((address >> 8U) - 0xC0U); }

  /** 正在驱动 $D000-$FFFF 读的卡（汉卡一类的内存卡）；没有时为空。 */
  [[nodiscard]] ExpansionCard* highDriver() const;

  /** 接收 $D000-$FFFF 写的卡都收到这次写。 */
  void writeHigh(std::uint16_t address, std::uint8_t value) const;

  /** 插着的 Z80 卡；没有时为空。 */
  [[nodiscard]] Z80Card* z80() const { return z80_; }

  /** 上电：每张卡上电。 */
  void powerOn() const;

  /** 复位：每张卡复位。 */
  void reset() const;

  /** 丢弃打印机接口卡里进行中的页（读档用）。 */
  void discardPrinterOutput() const;

  /** 每个槽里的卡的标识；空槽是空串，下标 0 不用。 */
  [[nodiscard]] std::vector<std::string_view> ids() const;

  /** 调试用的内存空间：每张卡的可读写存储 slotN.ram 与只读存储 slotN.rom（N 是槽号）。 */
  void appendSpaces(std::vector<contracts::hardware::MemorySpace>& spaces) const;

  /** 按空间名读槽里的卡的存储；空间不是槽里的卡的返回 false。@throws hardware.spaceOutOfRange。 */
  bool readSpace(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) const;

  /** 按空间名写槽里的卡的存储；空间不是槽里的卡的返回 false。@throws hardware.spaceOutOfRange、hardware.spaceReadOnly。 */
  bool writeSpace(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) const;

  /** 槽里的卡的槽 ROM 区里偏移 offset 处的调试说明。 */
  [[nodiscard]] contracts::hardware::AddressTarget describeSlotRom(unsigned slot, std::size_t offset) const;

  /** 槽里的卡驱动 $D000-$FFFF 时这个地址的调试说明。 */
  [[nodiscard]] contracts::hardware::AddressTarget describeHigh(unsigned slot, std::uint16_t address) const;

  /** 存档：槽位表（每个槽的卡标识）与每张卡的状态。 */
  void saveState(contracts::hardware::StateWriter& out) const;

  /**
   * 读档：槽位与存档不同时按存档重新插卡，再读每张卡的状态。
   * @throws hardware.stateCorrupt：存档里的卡这个机型插不了。
   */
  void loadState(contracts::hardware::StateReader& in);

 private:
  /** 造一张内置卡；认不出或机型插不了时为空。 */
  [[nodiscard]] std::unique_ptr<ExpansionCard> build(std::string_view id, unsigned slot) const;
  /** 重新计算缓存的 Z80 卡指针。 */
  void refresh();

  unsigned slotCount_;
  AppleCardContext context_;
  std::array<std::unique_ptr<ExpansionCard>, MAX_SLOTS + 1> cards_;
  Z80Card* z80_{nullptr};
};

}  // namespace ember::bootstrap
