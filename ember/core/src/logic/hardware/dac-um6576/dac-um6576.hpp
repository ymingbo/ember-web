/*
 * ------------------------------------------------------------------------
 * 名称：dac-um6576.hpp
 * 说明：6576 芯片组的 8 位 DAC $4027：输出语音（PCM）；输出电平经回调交给声音输出。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：DAC 与定时器同步，定时器模式下写入的值进入队列，
 *       攒够预填充后按定时器节拍依次输出；
 *       队列水位调节输出节拍，吸收中断造成的供样缺口；
 *       定时器没有允许时写入的值立即输出；
 *       DAC 的直流偏置与渐入渐出的“噗”声不模拟；读不驱动数据线。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <deque>
#include <functional>

#include "contracts/hardware/device.hpp"
#include "contracts/hardware/scheduler-state.hpp"
#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::logic::hardware {

/** 6576 的 DAC（$4027）。 */
class DacUm6576 final : public contracts::hardware::Device {
 public:
  explicit DacUm6576(contracts::hardware::Scheduler& scheduler) : scheduler_(scheduler) {}

  contracts::hardware::BusRead read(std::uint16_t /*address*/) override { return contracts::hardware::releaseBus(); }

  void write(std::uint16_t /*address*/, std::uint8_t value) override {
    if (timerRunning && timerRunning()) {
      enqueue(value);
      if (!playing_ && samples_.size() >= FIFO_TARGET) {
        playing_ = true;
        schedulePlayback();
      }
      return;
    }
    clearFifo();
    output(value);
  }

  void reset(bool /*power*/) override {
    clearFifo();
    output(0);
  }

  void onEvent(contracts::hardware::MasterTime /*when*/, std::uint32_t /*tag*/) override {
    eventId_ = contracts::hardware::NO_EVENT;
    if (!playing_) return;
    if ((timerRunning && !timerRunning()) || samples_.empty()) {
      playing_ = false;
      return;
    }
    output(samples_.front());
    samples_.pop_front();
    average_ += (static_cast<std::int32_t>(samples_.size()) * WATER_SCALE - average_) / 64;
    schedulePlayback();
  }

  /** 定时器是否允许计时（$4034 位 7）；没有设置回调时视为没有允许。 */
  std::function<bool()> timerRunning;

  /** 当前定时器一次完整下溢的主时钟周期数。 */
  std::function<contracts::hardware::MasterTime()> timerPeriodTicks;

  /** 输出电平变化时的回调（输出与复位时调用）。 */
  std::function<void(std::uint8_t)> onLevel;

  /** 当前输出电平。 */
  [[nodiscard]] std::uint8_t level() const { return level_; }

  /** 是否有写入的值在队列里等待播放。 */
  [[nodiscard]] bool hasPending() const { return !samples_.empty(); }

  /** 存档：输出电平、样本队列与播放状态；不触发回调，声音由 PSG 自己存。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("DAC6"));
    out.u8(level_);
    out.u32(static_cast<std::uint32_t>(samples_.size()));
    for (const std::uint8_t sample : samples_) out.u8(sample);
    out.boolean(playing_);
    out.i32(average_);
    contracts::hardware::saveEvent(out, scheduler_, eventId_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("DAC6"));
    level_ = in.u8();
    samples_.clear();
    for (std::uint32_t count = in.count(FIFO_CAPACITY); count > 0; --count) samples_.push_back(in.u8());
    playing_ = in.boolean();
    average_ = in.i32();
    eventId_ = contracts::hardware::loadEvent(in, scheduler_, *this);
  }

 private:
  /** 样本队列容量与开始播放的预填充量。 */
  static constexpr std::uint32_t FIFO_CAPACITY = 64;
  static constexpr std::uint32_t FIFO_TARGET = 24;
  /** 队列平均水位的定点小数位数。 */
  static constexpr std::int32_t WATER_SCALE = 256;

  void clearFifo() {
    if (eventId_ != contracts::hardware::NO_EVENT) scheduler_.cancel(eventId_);
    eventId_ = contracts::hardware::NO_EVENT;
    samples_.clear();
    playing_ = false;
    average_ = FIFO_TARGET * WATER_SCALE;
  }

  void schedulePlayback() {
    if (!playing_ || eventId_ != contracts::hardware::NO_EVENT) return;
    const contracts::hardware::MasterTime period = timerPeriodTicks ? timerPeriodTicks() : 1;
    if (period <= 0) {
      playing_ = false;
      return;
    }
    /* 队列平均水位每偏一个样本，输出周期调整约 1/1024。 */
    const contracts::hardware::MasterTime adjusted = period + period * (FIFO_TARGET * WATER_SCALE - average_) / (WATER_SCALE * 1024);
    eventId_ = scheduler_.scheduleAt(scheduler_.now() + adjusted, *this, 0);
  }

  void enqueue(std::uint8_t value) {
    if (samples_.size() == FIFO_CAPACITY) {
      output(samples_.front());
      samples_.pop_front();
    }
    samples_.push_back(value);
  }

  void output(std::uint8_t value) {
    level_ = value;
    if (onLevel) onLevel(value);
  }

  contracts::hardware::Scheduler& scheduler_;
  std::uint8_t level_{0};
  std::deque<std::uint8_t> samples_;
  bool playing_{false};
  std::int32_t average_{FIFO_TARGET * WATER_SCALE};
  contracts::hardware::EventId eventId_{contracts::hardware::NO_EVENT};
};

}  // namespace ember::logic::hardware
