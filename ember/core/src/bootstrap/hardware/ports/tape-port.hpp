/*
 * ------------------------------------------------------------------------
 * 名称：tape-port.hpp
 * 说明：磁带机在输入口上的接线：写 $4016 的位 0 是送给磁带的信号，
 *       读 $4016 的位 1 是磁带送回的信号；
 *       经典 FC（Family BASIC 数据录音机）与裕兴学习机共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：有读回使能的接法（经典 FC）：写 $4016 的位 2 为 0 时读回恒为 0；
 *       没有读回使能的接法总是读回磁带的信号；
 *       读磁带信号要推进磁带机，不是无副作用的。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>

#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/input-port-device.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "contracts/hardware/tape-deck.hpp"

namespace ember::bootstrap::hardware {

/** 磁带机的信号线。 */
class TapePort final : public contracts::hardware::InputPortDevice {
 public:
  /**
   * @param tape 磁带机的信号线，生存期要长于本对象。
   * @param readEnable 读回受写 $4016 的位 2 控制（经典 FC 的接法）。
   */
  TapePort(contracts::hardware::TapeLine& tape, bool readEnable) : tape_(tape), readEnable_(readEnable) {}

  /** 写 $4016：位 0 送给磁带，有读回使能时位 2 是使能。 */
  void write(std::uint16_t address, std::uint8_t value) override;

  /** 读 $4016：位 1 是磁带送回的信号，读回没有使能时为 0。 */
  contracts::hardware::BusRead read(std::uint16_t address) override;

  /** 存档：读回使能位（磁带机自己的状态不在这里，读档时保持现状）。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("TAPE"));
    out.boolean(readable_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("TAPE"));
    readable_ = in.boolean();
  }

 private:
  /** 磁带机的信号线。 */
  contracts::hardware::TapeLine& tape_;
  /** 读回受写 $4016 的位 2 控制。 */
  bool readEnable_;
  /** 读回使能：最近一次写 $4016 的位 2。 */
  bool readable_{false};
};

}  /* namespace ember::bootstrap::hardware */
