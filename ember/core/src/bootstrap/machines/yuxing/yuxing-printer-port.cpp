/*
 * ------------------------------------------------------------------------
 * 名称：yuxing-printer-port.cpp
 * 说明：裕兴学习机的打印机接口的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-22
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/yuxing/yuxing-printer-port.hpp"

#include "bootstrap/hardware/input-port.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

/** 写 $4016 的数据线、时钟线与锁存线；读 $4016 的位 1 是就绪。 */
constexpr std::uint8_t DATA_BIT = 0x01;
constexpr std::uint8_t CLOCK_BIT = 0x02;
constexpr std::uint8_t LATCH_BIT = 0x04;
/** 程序询问打印机是否就绪之前写出的空闲字：时钟线与锁存线为高。 */
constexpr std::uint8_t IDLE_WORD = 0x06;
constexpr std::uint8_t READY_BIT = 0x02;

}  /* namespace */

/** 时钟线的上升沿移入数据线，锁存线的下降沿把字节交给打印机。 */
void YuxingPrinterPort::write(std::uint16_t address, std::uint8_t value) {
  if (address != hardware::PORT_4016_ADDRESS) return;
  const std::uint8_t changed = static_cast<std::uint8_t>(last_ ^ value);
  if ((changed & CLOCK_BIT) != 0 && (value & CLOCK_BIT) != 0) shift_ = static_cast<std::uint8_t>((shift_ << 1) | (value & DATA_BIT));
  if ((changed & LATCH_BIT) != 0 && (value & LATCH_BIT) == 0 && printer_ != nullptr) printer_->writeData(shift_);
  last_ = value;
}

/** 只在最近一次写入恰好是空闲字、接着打印机且打印机不忙时报就绪。 */
hw::BusRead YuxingPrinterPort::read(std::uint16_t address) {
  const bool ready = address == hardware::PORT_4016_ADDRESS && last_ == IDLE_WORD && printer_ != nullptr && printer_->busyN();
  return ready ? hw::driveBus(READY_BIT, READY_BIT) : hw::releaseBus();
}

void YuxingPrinterPort::reset() {
  last_ = 0;
  shift_ = 0;
}

}  /* namespace ember::bootstrap */
