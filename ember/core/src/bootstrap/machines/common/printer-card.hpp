/*
 * ------------------------------------------------------------------------
 * 名称：printer-card.hpp
 * 说明：苹果类扩展槽的打印机接口卡：并口数据寄存器、文本口、状态寄存器与 PR#n 用的驱动程序。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：卡插在槽 n，寄存器按槽号译码：
 *       $C0n0 写：字节原样交给并口（位图与控制码）；
 *       $C0n1 写：Ember 的扩展文本口，字节交给文本适配排成位图行再交给并口
 *       （虚拟打印机只会画位图）；
 *       $CnC0-$CnC7 读：位 7 经多路器取状态，地址 0 是 Ack（反相），地址 4 是忙（不反相），
 *       其余地址的位 7 为 0；
 *       $Cn00 起的 26 字节是按接口卡行为重写的驱动程序（PR#n 用：去掉高位、等不忙、
 *       写文本口，回车后追加一个换行，返回时 A 不变）；原卡的驱动 ROM 没有收集到；
 *       并口必须活到本对象销毁。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "bootstrap/machines/common/expansion-card.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/slot-cards.hpp"
#include "logic/hardware/printer-text/printer-text.hpp"

namespace ember::bootstrap {

/** 打印机接口卡。 */
class PrinterCard final : public ExpansionCard {
 public:
  /** 驱动程序的长度。 */
  static constexpr std::size_t DRIVER_SIZE = 26;
  /** 状态寄存器在槽 ROM 区里的范围。 */
  static constexpr std::uint8_t STATUS_FIRST = 0xC0;
  static constexpr std::uint8_t STATUS_LAST = 0xC7;

  /**
   * @param slot 槽号。
   * @param port 接口卡接的并口。
   */
  PrinterCard(unsigned slot, contracts::hardware::ParallelPort& port);

  [[nodiscard]] std::string_view id() const override { return contracts::hardware::CARD_PRINTER; }

  /** 上电：并口复位，丢弃已排好的文本行。 */
  void powerOn() override;

  void writeDevice(std::uint8_t low, std::uint8_t value) override;
  [[nodiscard]] std::optional<std::uint8_t> readSlotRom(std::uint8_t offset) const override;

 private:
  /** 状态寄存器的读数；index 是地址的低 4 位。 */
  [[nodiscard]] std::uint8_t status(std::uint8_t index) const;

  contracts::hardware::ParallelPort& port_;
  logic::hardware::PrinterText text_;
  std::array<std::uint8_t, DRIVER_SIZE> driver_{};
};

}  // namespace ember::bootstrap
