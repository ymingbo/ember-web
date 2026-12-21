/*
 * ------------------------------------------------------------------------
 * 名称：parallel-port-switch.hpp
 * 说明：并口切换器：主板的并口固定接它，它把数据与状态线转给当前选中的设备
 *       （打印机或 PC 通讯电缆），没选设备时与没有接设备的并口相同。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-17
 * 备注：端口设备切换（machines.setPortDevice）即时生效，与真机插拔一样；
 *       切换只改转发目标，各设备自己的状态由主机在 setPortDevice 里接通/断开。
 * ------------------------------------------------------------------------
 */

#pragma once

#include "contracts/hardware/parallel-port.hpp"

namespace ember::bootstrap::hardware {

/** 并口切换器：把并口访问转发给当前选中的设备。 */
class ParallelPortSwitch final : public contracts::hardware::ParallelPort {
 public:
  /** 选中一个设备；为空时回到没有接设备的状态。 */
  void selectDevice(contracts::hardware::ParallelPort* port) { active_ = port != nullptr ? port : &null_; }

  void writeData(std::uint8_t value) override { active_->writeData(value); }
  void setStrobeN(bool high) override { active_->setStrobeN(high); }
  void setSelectPrinterN(bool high) override { active_->setSelectPrinterN(high); }
  void setLineFeedN(bool high) override { active_->setLineFeedN(high); }
  void setReset(bool high) override { active_->setReset(high); }
  [[nodiscard]] bool ack() const override { return active_->ack(); }
  [[nodiscard]] bool paperOut() const override { return active_->paperOut(); }
  [[nodiscard]] bool select() const override { return active_->select(); }
  [[nodiscard]] bool error() const override { return active_->error(); }
  [[nodiscard]] bool busyN() const override { return active_->busyN(); }
  void reset() override { active_->reset(); }
  [[nodiscard]] bool attached() const override { return active_->attached(); }

 private:
  contracts::hardware::NullParallelPort null_;
  contracts::hardware::ParallelPort* active_{&null_};
};

}  /* namespace ember::bootstrap::hardware */