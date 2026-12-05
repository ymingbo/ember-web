/*
 * ------------------------------------------------------------------------
 * 名称：hardware-catalog.hpp
 * 说明：硬件契约：设备目录：按类型名检查与创建主机里已有的设备，供插件清单的 hardware 引用；
 *       以及设备创建时能用到的主机资源。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：目录的实现在组装根（bootstrap/hardware），插件只能按类型名选择设备，不能改设备内部。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/floppy-bay.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/scheduler.hpp"

namespace ember::contracts::hardware {

/** 设备创建时能用到的主机资源。 */
struct DeviceEnvironment {
  /** 主机的调度器，设备按它推进时间。 */
  Scheduler& scheduler;
  /** 主时钟频率（赫兹）。 */
  double masterClockHz{0};
  /** 每秒的帧数，按卡带声明的制式。 */
  double framesPerSecond{0};
  /** CPU 的时钟域。 */
  ClockDomain cpuClock{1};
  /** 主机的软驱；主机没有软驱时为空。 */
  FloppyBay* floppy{nullptr};
  /**
   * 主机的并口：接着主机的打印机，或者没有打印机的空口；设备把数据与控制线送给它，从它读状态线。
   */
  ParallelPort& parallel;
};

/** 设备的角色：输入口设备或卡带地址范围内的设备。 */
enum class DeviceRole : std::uint8_t { Port, Bus };

/** 一种设备的特性：主机据此决定要不要接收键盘、捕获鼠标、接打印机。 */
struct DeviceTraits {
  /** 是键盘：收键盘事件，可以写键位表。 */
  bool keyboard{false};
  /** 是鼠标：收鼠标事件，主机要捕获鼠标。 */
  bool mouse{false};
  /** 用到主机的打印机。 */
  bool printer{false};
};

/** 设备目录：按类型名创建主机里已有的设备，供插件清单的 hardware 引用。 */
class HardwareCatalog {
 public:
  virtual ~HardwareCatalog() = default;

  /** 是否有这种角色、这个类型名的设备。 */
  [[nodiscard]] virtual bool knows(DeviceRole role, std::string_view type) const = 0;

  /**
   * 一种设备的特性。
   *
   * @param role 设备的角色。
   * @param type 类型名。
   * @return 特性；没有这种设备时全为 false。
   */
  [[nodiscard]] virtual DeviceTraits traits(DeviceRole role, std::string_view type) const = 0;

  /**
   * 检查清单里的一个设备声明（选项、键位、寄存器名）。
   *
   * @param role 设备的角色。
   * @param spec 设备声明。
   * @return 合格返回空字符串，否则返回说明。
   */
  [[nodiscard]] virtual std::string check(DeviceRole role, const HardwareDevice& spec) const = 0;

  /**
   * 创建输入口设备。
   *
   * @param spec 设备声明，要先经 check 检查。
   * @param environment 主机资源。
   * @return 设备。
   * @throws shared::CoreError hardware.deviceUnknown：
   *   没有这种输入口设备；hardware.floppyUnavailable：设备要软驱，主机没有。
   */
  [[nodiscard]] virtual std::unique_ptr<PortDevice> createPort(const HardwareDevice& spec, const DeviceEnvironment& environment) const = 0;

  /**
   * 创建卡带地址范围内的设备。
   *
   * @param spec 设备声明，要先经 check 检查。
   * @param environment 主机资源。
   * @return 设备。
   * @throws shared::CoreError 同 createPort。
   */
  [[nodiscard]] virtual std::unique_ptr<CartridgeDevice> createBus(const HardwareDevice& spec, const DeviceEnvironment& environment) const = 0;
};

}  /* namespace ember::contracts::hardware */
