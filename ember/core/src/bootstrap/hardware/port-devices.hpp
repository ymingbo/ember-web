/*
 * ------------------------------------------------------------------------
 * 名称：port-devices.hpp
 * 说明：机型的端口记录：手柄口 1、手柄口 2、并口、串口现在各接着什么设备；各整机机型共用，
 *       机型按它决定手柄、鼠标、打印机是否接通。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：端口与设备的名字见 contracts/hardware/port-devices.hpp；
 *       默认接法：两个手柄口接手柄，并口接打印机，串口什么也不接；机型有不同的默认值时自己改；
 *       不认识的端口名抛出 hardware.portNotFound，设备名不检查（机型自己决定认哪些）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <string>
#include <string_view>

#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/port-devices.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap::hardware {

/** 机型的端口记录。 */
class PortDevices {
 public:
  PortDevices()
      : devices_{std::string(contracts::hardware::DEVICE_JOYPAD), std::string(contracts::hardware::DEVICE_JOYPAD), std::string(contracts::hardware::DEVICE_PRINTER),
                 std::string(contracts::hardware::DEVICE_NONE)} {}

  /** 记下一个端口接的设备。@throws shared::CoreError hardware.portNotFound：没有这个端口。 */
  void set(std::string_view port, std::string_view device) { devices_[indexOf(port)] = std::string(device); }

  /** 一个端口现在接的设备。@throws shared::CoreError hardware.portNotFound：没有这个端口。 */
  [[nodiscard]] const std::string& at(std::string_view port) const { return devices_[indexOf(port)]; }

  /** 手柄口 index（0 是手柄口 1，1 是手柄口 2）上是不是手柄。 */
  [[nodiscard]] bool padPlugged(unsigned index) const { return devices_[index == 0 ? 0 : 1] == contracts::hardware::DEVICE_JOYPAD; }

  /** 有没有端口接着这种设备。 */
  [[nodiscard]] bool has(std::string_view device) const {
    for (const std::string& assigned : devices_) {
      if (assigned == device) return true;
    }
    return false;
  }

  /** 设备接在哪个手柄口上：0 或 1；没有接在手柄口上时为 -1。 */
  [[nodiscard]] int padOf(std::string_view device) const {
    if (devices_[0] == device) return 0;
    if (devices_[1] == device) return 1;
    return -1;
  }

 private:
  [[nodiscard]] static std::size_t indexOf(std::string_view port) {
    if (port == contracts::hardware::PORT_PAD1) return 0;
    if (port == contracts::hardware::PORT_PAD2) return 1;
    if (port == contracts::hardware::PORT_PARALLEL) return 2;
    if (port == contracts::hardware::PORT_SERIAL) return 3;
    throw shared::CoreError(contracts::hardware::ERROR_PORT_NOT_FOUND, "没有这个端口：" + std::string(port));
  }

  /** 手柄口 1、手柄口 2、并口、串口。 */
  std::array<std::string, 4> devices_;
};

}  /* namespace ember::bootstrap::hardware */
