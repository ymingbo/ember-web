/*
 * ------------------------------------------------------------------------
 * 名称：floppy-bay.hpp
 * 说明：组装根：软驱接入口的实现，
 *       把主机持有的软驱驱动器与软驱活动通知包装成设备目录用的 FloppyBay。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：驱动器由主机型号目录创建，多台主机先后接入；设备创建时接入、销毁时解除，盘片留在驱动器里。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <functional>
#include <memory>
#include <utility>

#include "contracts/hardware/floppy-activity.hpp"
#include "contracts/hardware/floppy-bay.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"

namespace ember::bootstrap {

/** 标准的软驱接入口。 */
class StandardFloppyBay final : public contracts::hardware::FloppyBay {
 public:
  /**
   * @param drive 软驱 A。
   * @param activity 马达变化的接收方，可以为空。
   */
  StandardFloppyBay(std::shared_ptr<logic::hardware::StandardFloppyDrive> drive, contracts::hardware::FloppyActivity* activity) : drive_(std::move(drive)), activity_(activity) {}

  contracts::hardware::FloppyDrive& drive() override { return *drive_; }

  void attach(const void* owner) override {
    drive_->attach(owner, activity_ == nullptr ? std::function<void(bool)>() : [activity = activity_](bool on) { activity->motorChanged(0, on); });
  }

  void detach(const void* owner) override { drive_->detach(owner); }

 private:
  std::shared_ptr<logic::hardware::StandardFloppyDrive> drive_;
  contracts::hardware::FloppyActivity* activity_;
};

}  /* namespace ember::bootstrap */
