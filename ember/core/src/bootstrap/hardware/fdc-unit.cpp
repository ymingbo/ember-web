/*
 * ------------------------------------------------------------------------
 * 名称：fdc-unit.cpp
 * 说明：软驱装配件的实现，见 fdc-unit.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/fdc-unit.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

/** 步长按主时钟换算，轮询步数取共用的常数，驱动器接在 A。 */
FdcUnit::FdcUnit(hw::Scheduler& scheduler, hw::InterruptSink& interrupts, double masterClockHz,
                 hw::FloppyDrive& drive, std::uint8_t interruptSource)
    : controller_(scheduler, interrupts, interruptSource, fdcStepTicks(masterClockHz), FDC_POLL_STEPS) {
  controller_.attachDrive(0, &drive);
}

}  /* namespace ember::bootstrap::hardware */
