/*
 * ------------------------------------------------------------------------
 * 名称：printer-card.hpp
 * 说明：苹果 II 类机型槽 1 的打印机接口卡：并口数据寄存器、文本口、状态寄存器与 PR#1 用的驱动程序。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：寄存器（由主板按槽 1 的地址译码后交给本卡）：
 *       $C090 写：字节原样交给并口（位图与控制码）；
 *       $C091 写：Ember 的扩展文本口，字节交给文本适配排成位图行再交给并口
 *       （虚拟打印机只会画位图）；
 *       $C1C0-$C1C7 读：位 7 经多路器取状态，地址 0 是 Ack（反相），地址 4 是忙（不反相），
 *       其余地址的位 7 为 0；
 *       $C100 起的 26 字节是按接口卡行为重写的驱动程序（PR#1 用：去掉高位、等不忙、
 *       写文本口，回车后追加一个换行，返回时 A 不变）；原卡的驱动 ROM 没有收集到；
 *       并口必须活到本对象销毁。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "contracts/hardware/parallel-port.hpp"
#include "logic/hardware/printer-text/printer-text.hpp"

namespace ember::bootstrap {

/** 槽 1 的打印机接口卡。 */
class PrinterCard final {
 public:
  /** 数据寄存器与文本口在 $C0xx 里的低 8 位地址。 */
  static constexpr std::uint8_t DATA_REGISTER = 0x90;
  static constexpr std::uint8_t TEXT_REGISTER = 0x91;
  /** 驱动程序的起点与长度，以及状态寄存器的范围。 */
  static constexpr std::uint16_t ROM_FIRST = 0xC100;
  static constexpr std::size_t ROM_SIZE = 26;
  static constexpr std::uint16_t STATUS_FIRST = 0xC1C0;
  static constexpr std::uint16_t STATUS_LAST = 0xC1C7;

  /** @param port 接口卡接的并口。 */
  explicit PrinterCard(contracts::hardware::ParallelPort& port);

  /** 上电：并口复位，丢弃已排好的文本行。 */
  void powerOn();

  /** 这个 CPU 地址是否落在驱动程序里。 */
  [[nodiscard]] static bool ownsRom(std::uint16_t address) { return address >= ROM_FIRST && address < ROM_FIRST + ROM_SIZE; }
  /** 这个 CPU 地址是否落在状态寄存器里。 */
  [[nodiscard]] static bool ownsStatus(std::uint16_t address) { return address >= STATUS_FIRST && address <= STATUS_LAST; }

  /** 驱动程序里的一个字节。 */
  [[nodiscard]] std::uint8_t romByte(std::size_t offset) const;
  /** 状态寄存器的读数；index 是地址的低 4 位。 */
  [[nodiscard]] std::uint8_t status(std::uint8_t index) const;

  /** 写数据寄存器：字节原样交给并口，同时产生选通。 */
  void writeData(std::uint8_t value) { port_.writeData(value); }
  /** 写文本口：字节交给文本适配。 */
  void writeText(std::uint8_t value) { text_.write(value); }

 private:
  contracts::hardware::ParallelPort& port_;
  logic::hardware::PrinterText text_;
};

}  // namespace ember::bootstrap
