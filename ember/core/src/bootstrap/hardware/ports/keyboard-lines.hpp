/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-lines.hpp
 * 说明：扫描式键盘在输入口上的接线：
 *       写 $4016 的整个字节给键盘选行列，读 $4017 时键盘驱动它的数据位；
 *       机型自带的键盘与设备目录里的扫描式键盘设备共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：键盘模块要有 write(值)、read() 与 DATA_MASK（读 $4017 时驱动的位）；键盘由调用方持有。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>

#include "bootstrap/hardware/input-port.hpp"
#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/input-port-device.hpp"

namespace ember::bootstrap::hardware {

/** 扫描式键盘的信号线，Keyboard 是键盘模块。 */
template <typename Keyboard>
class KeyboardLines final : public contracts::hardware::InputPortDevice {
 public:
  /** @param keyboard 键盘，生存期要长于本对象。 */
  explicit KeyboardLines(Keyboard& keyboard) : keyboard_(keyboard) {}

  /** 写 $4016 的整个字节交给键盘。 */
  void write(std::uint16_t address, std::uint8_t value) override {
    if (address == PORT_4016_ADDRESS) keyboard_.write(value);
  }

  /** 读 $4017 时驱动键盘的数据位，读 $4016 不驱动。 */
  contracts::hardware::BusRead read(std::uint16_t address) override {
    if (address != PORT_4017_ADDRESS) return contracts::hardware::releaseBus();
    return contracts::hardware::driveBus(keyboard_.read(), Keyboard::DATA_MASK);
  }

 private:
  /** 键盘。 */
  Keyboard& keyboard_;
};

}  /* namespace ember::bootstrap::hardware */
