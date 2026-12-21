/*
 * ------------------------------------------------------------------------
 * 名称：printer-card.cpp
 * 说明：苹果类扩展槽的打印机接口卡的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/common/printer-card.hpp"

namespace ember::bootstrap {

namespace {

constexpr std::uint8_t STATUS_ACK = 0;
constexpr std::uint8_t STATUS_BUSY = 4;
/** 设备选择区里的数据寄存器与文本口。 */
constexpr std::uint8_t DATA_REGISTER = 0;
constexpr std::uint8_t TEXT_REGISTER = 1;
/** 驱动程序里等待忙信号的子程序的偏移。 */
constexpr std::uint8_t WAIT_ROUTINE = 0x11;

}  // namespace

PrinterCard::PrinterCard(unsigned slot, contracts::hardware::ParallelPort& port) : ExpansionCard(slot), port_(port), text_(port) {
  // 驱动程序：去掉高位后等 $CnC4 不忙再写文本口 $C0n1，遇到回车再追加一个换行。
  const auto page = static_cast<std::uint8_t>(0xC0U + slot);
  const auto text = static_cast<std::uint8_t>(0x80U + slot * 0x10U + TEXT_REGISTER);
  driver_ = {
      0x48,                              // Cn00 PHA
      0x29, 0x7F,                        // Cn01 AND #$7F
      0x20, WAIT_ROUTINE, page,          // Cn03 JSR $Cn11
      0xC9, 0x0D,                        // Cn06 CMP #$0D
      0xD0, 0x05,                        // Cn08 BNE $Cn0F
      0xA9, 0x0A,                        // Cn0A LDA #$0A
      0x20, WAIT_ROUTINE, page,          // Cn0C JSR $Cn11
      0x68,                              // Cn0F PLA
      0x60,                              // Cn10 RTS
      0x2C, 0xC0 + STATUS_BUSY, page,    // Cn11 BIT $CnC4
      0x30, 0xFB,                        // Cn14 BMI $Cn11
      0x8D, text, 0xC0,                  // Cn16 STA $C0n1
      0x60,                              // Cn19 RTS
  };
}

void PrinterCard::powerOn() {
  port_.reset();
  text_.clear();
}

void PrinterCard::writeDevice(std::uint8_t low, std::uint8_t value) {
  if (low == DATA_REGISTER) port_.writeData(value);
  else if (low == TEXT_REGISTER) text_.write(value);
}

std::optional<std::uint8_t> PrinterCard::readSlotRom(std::uint8_t offset) const {
  if (offset < DRIVER_SIZE) return driver_[offset];
  if (offset >= STATUS_FIRST && offset <= STATUS_LAST) return status(offset & 0x0FU);
  return std::nullopt;
}

std::uint8_t PrinterCard::status(std::uint8_t index) const {
  // 状态经一片 8 选 1 的多路器送到数据线位 7：Ack 经反相、忙不反相。
  if (index == STATUS_ACK) return port_.ack() ? 0x00 : 0x80;
  if (index == STATUS_BUSY) return port_.busyN() ? 0x00 : 0x80;
  return 0x00;
}

}  // namespace ember::bootstrap
