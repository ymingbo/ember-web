/*
 * ------------------------------------------------------------------------
 * 名称：floppy-bay.hpp
 * 说明：硬件契约：主机提供给设备的软驱接入口：驱动器是独立于主机的设备，盘片随时可以插拔。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：设备创建时接入，销毁时解除；马达的开关经主机的软驱活动通知界面。
 * ------------------------------------------------------------------------
 */

#pragma once

#include "contracts/hardware/floppy-drive.hpp"

namespace ember::contracts::hardware {

/** 主机提供的软驱接入口。 */
class FloppyBay {
 public:
  virtual ~FloppyBay() = default;

  /** 驱动器。 */
  virtual FloppyDrive& drive() = 0;

  /** owner 接入驱动器；之后马达的开关经主机的软驱活动通知界面。 */
  virtual void attach(const void* owner) = 0;

  /** 解除 owner 的接入；新的接入者已经接入时不受影响。 */
  virtual void detach(const void* owner) = 0;
};

}  /* namespace ember::contracts::hardware */
