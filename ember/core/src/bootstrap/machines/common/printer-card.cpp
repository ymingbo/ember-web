/*
 * ------------------------------------------------------------------------
 * 名称：printer-card.cpp
 * 说明：苹果 II 类机型槽 1 的打印机接口卡的实现。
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

/** 驱动程序：去掉高位后等 $C1C4 不忙再写文本口 $C091，遇到回车再追加一个换行。 */
constexpr std::array<std::uint8_t, PrinterCard::ROM_SIZE> DRIVER = {
    0x48,              // C100 PHA
    0x29, 0x7F,        // C101 AND #$7F
    0x20, 0x11, 0xC1,  // C103 JSR $C111
    0xC9, 0x0D,        // C106 CMP #$0D
    0xD0, 0x05,        // C108 BNE $C10F
    0xA9, 0x0A,        // C10A LDA #$0A
    0x20, 0x11, 0xC1,  // C10C JSR $C111
    0x68,              // C10F PLA
    0x60,              // C110 RTS
    0x2C, 0xC4, 0xC1,  // C111 BIT $C1C4
    0x30, 0xFB,        // C114 BMI $C111
    0x8D, 0x91, 0xC0,  // C116 STA $C091
    0x60,              // C119 RTS
};

}  // namespace

PrinterCard::PrinterCard(contracts::hardware::ParallelPort& port) : port_(port), text_(port) {}

void PrinterCard::powerOn() {
  port_.reset();
  text_.clear();
}

std::uint8_t PrinterCard::romByte(std::size_t offset) const { return DRIVER[offset]; }

std::uint8_t PrinterCard::status(std::uint8_t index) const {
  // 状态经一片 8 选 1 的多路器送到数据线位 7：Ack 经反相、忙不反相。
  if (index == STATUS_ACK) return port_.ack() ? 0x00 : 0x80;
  if (index == STATUS_BUSY) return port_.busyN() ? 0x00 : 0x80;
  return 0x00;
}

}  // namespace ember::bootstrap
