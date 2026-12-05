/*
 * ------------------------------------------------------------------------
 * 名称：bbg-input-lines.hpp
 * 说明：主机型号 bbg（步步高学习机）的 $4016-$4017 接线与鼠标的信号线，供共用输入口
 *       （bootstrap/hardware/input-port.hpp）组装。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：读 $4016：位 0 是手柄 1 的数据线，其余位为 0，同时让鼠标记一次读 $4016；
 *       读 $4017：位 5-7 为 1，位 1-4 是键盘当前半边的 4 个键，
 *       位 0 是鼠标的串行线；$4017 不接手柄 2；
 *       写 $4016：位 0 是手柄的锁存线，整个字节同时给键盘与鼠标；写 $4017：APU 的帧计数器；
 *       读 $4016 会推进手柄与鼠标，不是无副作用的。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>

#include "bootstrap/hardware/input-port.hpp"
#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/input-port-device.hpp"
#include "logic/hardware/mouse-bbg/mouse-bbg.hpp"

namespace ember::bootstrap {

/**
 * 步步高输入口的接线：$4016 只接手柄 1 的数据线（位 0），其余位为 0；$4017 不接手柄，位 5-7 为 1。
 */
inline constexpr std::array<hardware::InputPortWiring, 2> BBG_INPUT_WIRING{{{0x01, 0xFE, 0x00}, {0x00, 0xFF, 0xE0}}};

/**
 * 步步高鼠标的信号线：读 $4016 让鼠标记一次读，读 $4017 的位 0 是鼠标的串行线，写 $4016 交给鼠标。
 */
class BbgMouseLines final : public contracts::hardware::InputPortDevice {
 public:
  /** @param mouse 鼠标，生存期要长于本对象。 */
  explicit BbgMouseLines(logic::hardware::MouseBbg& mouse) : mouse_(mouse) {}

  void write(std::uint16_t address, std::uint8_t value) override {
    if (address == hardware::PORT_4016_ADDRESS) mouse_.write(value);
  }

  contracts::hardware::BusRead read(std::uint16_t address) override {
    if (address == hardware::PORT_4016_ADDRESS) {
      mouse_.noteStatusRead();
      return contracts::hardware::releaseBus();
    }
    return contracts::hardware::driveBus(mouse_.readLine(), MOUSE_LINE_BIT);
  }

 private:
  /** 鼠标的串行线：读 $4017 的位 0。 */
  static constexpr std::uint8_t MOUSE_LINE_BIT = 0x01;

  /** 鼠标。 */
  logic::hardware::MouseBbg& mouse_;
};

}  /* namespace ember::bootstrap */
