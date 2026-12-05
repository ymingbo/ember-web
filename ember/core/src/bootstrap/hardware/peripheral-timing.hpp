/*
 * ------------------------------------------------------------------------
 * 名称：peripheral-timing.hpp
 * 说明：软驱控制器与打印机的时间常数：各机型与卡带设备共用，只依赖主时钟频率。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：软驱控制器的步长以主时钟 26,601,712 赫兹时的 64 个周期（约 2.4 微秒）为准，
 *       其他主时钟按比例换算。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>

#include "contracts/hardware/scheduler.hpp"

namespace ember::bootstrap::hardware {

/** 软驱控制器轮询一个驱动器占的步数（约 220 微秒）。 */
inline constexpr unsigned FDC_POLL_STEPS = 91;

/** 软驱控制器请求中断时报给中断接收方的来源位。 */
inline constexpr std::uint8_t FDC_INTERRUPT_SOURCE = 0x08;

/** 打印机没有数据多久之后纸停到撕纸位置、输出当前页（不结束这一页），单位秒。 */
inline constexpr double PRINTER_TIMEOUT_SECONDS = 3.0;

/** 定软驱步长时所用的主时钟频率（赫兹）。 */
inline constexpr double FDC_STEP_REFERENCE_CLOCK_HZ = 26'601'712.0;

/** 在 FDC_STEP_REFERENCE_CLOCK_HZ 下软驱一步的主时钟周期数。 */
inline constexpr double FDC_STEP_REFERENCE_TICKS = 64.0;

/**
 * 软驱控制器状态机每一步的主时钟周期数（约 2.4 微秒，是软驱自己的节拍，与 CPU 分频无关）。
 *
 * @param masterClockHz 机器的主时钟频率（赫兹）。
 * @return 每一步的主时钟周期数，至少为 1。
 */
constexpr contracts::hardware::MasterTime fdcStepTicks(double masterClockHz) {
  const auto ticks = static_cast<contracts::hardware::MasterTime>(
      FDC_STEP_REFERENCE_TICKS * masterClockHz / FDC_STEP_REFERENCE_CLOCK_HZ + 0.5);
  return ticks < 1 ? 1 : ticks;
}

/**
 * 打印机没有数据多久之后纸停到撕纸位置，换算成主时钟周期数。
 *
 * @param masterClockHz 机器的主时钟频率（赫兹）。
 * @return 超时的主时钟周期数。
 */
constexpr contracts::hardware::MasterTime printerTimeoutTicks(double masterClockHz) {
  return static_cast<contracts::hardware::MasterTime>(PRINTER_TIMEOUT_SECONDS * masterClockHz + 0.5);
}

}  /* namespace ember::bootstrap::hardware */
