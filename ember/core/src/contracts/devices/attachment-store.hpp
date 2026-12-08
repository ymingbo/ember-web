/*
 * ------------------------------------------------------------------------
 * 名称：attachment-store.hpp
 * 说明：devices 契约：接入设置的存取。启动时读出上次保存的设置，每次变化后整体写回。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：实现在 infra/devices，保存到用户数据目录的 config/devices.json；读不到或内容不合格时给出默认设置（全部是虚拟设备），不影响启动。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string>

#include "contracts/devices/generated/devices.hpp"

namespace ember::contracts::devices {

/** 接入设置的存取。 */
class AttachmentStore {
 public:
  virtual ~AttachmentStore() = default;

  /** 读出保存的设置；没有保存过、读不到或内容不合格时返回默认设置。 */
  [[nodiscard]] virtual TapeAttachmentSetting load() = 0;

  /**
   * 保存设置。
   * @param failure 写不进去时写入原因；设置仍然在内存里生效。
   * @return 是否保存成功。
   */
  virtual bool save(const TapeAttachmentSetting& tape, std::string& failure) = 0;
};

}  // namespace ember::contracts::devices
