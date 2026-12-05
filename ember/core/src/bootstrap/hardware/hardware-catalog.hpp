/*
 * ------------------------------------------------------------------------
 * 名称：hardware-catalog.hpp
 * 说明：组装根：设备目录的实现。登记主机里已有的、能接在输入口或卡带地址范围内的设备，
 *       插件清单的 hardware 按类型名引用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：设备的行为在 logic/hardware，每种设备的检查与创建在 devices/<类型>.*，
 *       把它们包装成统一的设备接口（见 contracts/hardware/cartridge-device.hpp）；
 *       类型清单是 hardware-catalog.cpp 的两张登记表，增加设备时在那里加一行。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 程序自带的设备目录；组装根只创建一份，插件登记与主机型号目录共用。 */
class StandardHardwareCatalog final : public contracts::hardware::HardwareCatalog {
 public:
  [[nodiscard]] bool knows(contracts::hardware::DeviceRole role, std::string_view type) const override;
  [[nodiscard]] contracts::hardware::DeviceTraits traits(contracts::hardware::DeviceRole role,
                                                         std::string_view type) const override;
  [[nodiscard]] std::string check(contracts::hardware::DeviceRole role,
                                  const contracts::hardware::HardwareDevice& spec) const override;
  [[nodiscard]] std::unique_ptr<contracts::hardware::PortDevice> createPort(
      const contracts::hardware::HardwareDevice& spec,
      const contracts::hardware::DeviceEnvironment& environment) const override;
  [[nodiscard]] std::unique_ptr<contracts::hardware::CartridgeDevice> createBus(
      const contracts::hardware::HardwareDevice& spec,
      const contracts::hardware::DeviceEnvironment& environment) const override;
};

}  /* namespace ember::bootstrap::hardware */
