/*
 * ------------------------------------------------------------------------
 * 名称：tape-port.cpp
 * 说明：磁带机在输入口上的接线的实现，见 tape-port.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/ports/tape-port.hpp"

#include "bootstrap/hardware/input-port.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

/** 写 $4016 的位 0 送给磁带，位 2 是读回使能；读 $4016 的位 1 是磁带送回的信号。 */
constexpr std::uint8_t TAPE_OUTPUT_BIT = 0x01;
constexpr std::uint8_t TAPE_ENABLE_BIT = 0x04;
constexpr std::uint8_t TAPE_INPUT_BIT = 0x02;

}  /* namespace */

void TapePort::write(std::uint16_t address, std::uint8_t value) {
  if (address != PORT_4016_ADDRESS) return;
  tape_.drive((value & TAPE_OUTPUT_BIT) != 0);
  readable_ = (value & TAPE_ENABLE_BIT) != 0;
}

/** 读回没有使能时不读磁带（不推进磁带机），位 1 读出 0。 */
hw::BusRead TapePort::read(std::uint16_t address) {
  if (address != PORT_4016_ADDRESS) return hw::releaseBus();
  const bool level = (!readEnable_ || readable_) && tape_.level();
  return hw::driveBus(level ? TAPE_INPUT_BIT : std::uint8_t{0}, TAPE_INPUT_BIT);
}

}  /* namespace ember::bootstrap::hardware */
