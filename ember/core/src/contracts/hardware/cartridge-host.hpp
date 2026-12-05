/*
 * ------------------------------------------------------------------------
 * 名称：cartridge-host.hpp
 * 说明：硬件契约：主机给卡带用的接口：
 *       手柄口的集合（脚本经 ctx.pad 设置各口的按键）、磁带机的数据线、
 *       调度器与 CPU 时钟域（ctx.cycle、ctx.timer），以及卡带清单声明的设备（ctx.device）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：卡带只经这个接口使用主机的资源；没有的资源返回空，由卡带按“主机没有”处理。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "contracts/hardware/scheduler.hpp"

namespace ember::contracts::hardware {

class TapeLine;
class CartridgeDevice;

/** 主机给卡带用的接口。 */
class CartridgeHost {
 public:
  virtual ~CartridgeHost() = default;

  /** 手柄口的个数。 */
  [[nodiscard]] virtual unsigned padPortCount() const = 0;

  /**
   * 设置某个手柄口上标准手柄的按键。
   *
   * @param port 手柄口编号，从 0 开始；没有这个口时报错。
   * @param buttons 按键掩码，位见 pad_button。
   */
  virtual void setButtons(unsigned port, std::uint8_t buttons) = 0;

  /** 主机上的磁带机数据线；没有磁带机时为空。 */
  [[nodiscard]] virtual TapeLine* tapeLine() { return nullptr; }

  /** 主机的调度器，卡带的计时（ctx.timer）与周期计数（ctx.cycle）用；主机没有时为空。 */
  [[nodiscard]] virtual Scheduler* cartridgeScheduler() { return nullptr; }

  /** CPU 的时钟域：卡带按 CPU 周期计时；没有调度器时不使用。 */
  [[nodiscard]] virtual ClockDomain cartridgeCpuClock() const { return ClockDomain{1}; }

  /**
   * 卡带清单声明的设备（输入口设备与卡带地址范围内的设备），按清单里的标识取；设备归主机所有。
   *
   * @param id 清单里的标识。
   * @return 设备；没有这个设备时为空。
   */
  [[nodiscard]] virtual CartridgeDevice* cartridgeDevice(std::string_view id) {
    static_cast<void>(id);
    return nullptr;
  }
};

}  /* namespace ember::contracts::hardware */
