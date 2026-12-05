/*
 * ------------------------------------------------------------------------
 * 名称：fdc-unit.hpp
 * 说明：软驱装配件：按主时钟频率换算好步长的软驱控制器，接上驱动器 A 与中断接收方；
 *       步步高、邦谷、小霸王 97、裕兴、小霸王 SB2000 五种学习机与设备类型 fdc-upd765 共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：时间常数见 peripheral-timing.hpp；驱动器由主机或软驱接入口持有，本装配件只引用它，
 *       驱动器接到哪台主机（attach、detach）仍由持有者负责。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>

#include "bootstrap/hardware/peripheral-timing.hpp"
#include "contracts/hardware/floppy-drive.hpp"
#include "contracts/hardware/interrupt-sink.hpp"
#include "contracts/hardware/scheduler.hpp"
#include "logic/hardware/fdc-upd765/fdc-upd765.hpp"

namespace ember::bootstrap::hardware {

/** 接好驱动器 A 的软驱控制器。控制器引用调度器与中断接收方，所以本对象不能复制或移动。 */
class FdcUnit {
 public:
  /**
   * 创建控制器并接上驱动器 A。
   *
   * @param scheduler 主机的调度器。
   * @param interrupts 控制器请求中断时的接收方。
   * @param masterClockHz 主时钟频率，控制器的步长按它换算。
   * @param drive 驱动器 A，生存期要长于本对象。
   * @param interruptSource 请求中断时报给接收方的来源位。
   */
  FdcUnit(contracts::hardware::Scheduler& scheduler, contracts::hardware::InterruptSink& interrupts,
          double masterClockHz, contracts::hardware::FloppyDrive& drive,
          std::uint8_t interruptSource = FDC_INTERRUPT_SOURCE);

  FdcUnit(const FdcUnit&) = delete;
  FdcUnit& operator=(const FdcUnit&) = delete;
  FdcUnit(FdcUnit&&) = delete;
  FdcUnit& operator=(FdcUnit&&) = delete;
  ~FdcUnit() = default;

  /** 软驱控制器，主板按各自的接线读写它。 */
  [[nodiscard]] logic::hardware::FdcUpd765& controller() { return controller_; }
  [[nodiscard]] const logic::hardware::FdcUpd765& controller() const { return controller_; }

  /**
   * 上电或复位控制器。
   *
   * @param power true 为上电，false 为复位。
   */
  void reset(bool power) { controller_.reset(power); }

 private:
  /** 软驱控制器。 */
  logic::hardware::FdcUpd765 controller_;
};

}  /* namespace ember::bootstrap::hardware */
