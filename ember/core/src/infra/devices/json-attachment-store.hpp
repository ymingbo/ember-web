/*
 * ------------------------------------------------------------------------
 * 名称：json-attachment-store.hpp
 * 说明：接入设置的文件存取：保存到 config/devices.json。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：文件格式 { "version": 1, "tape": 磁带机的接入设置 }；读不到、不是合法 JSON、版本不认识或内容不合格时用默认设置（虚拟设备）并写一条错误日志，不影响启动；
 *       先写临时文件再改名；写不进去时返回失败，由调用方决定怎么处理。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <filesystem>
#include <memory>

#include "contracts/devices/attachment-store.hpp"
#include "platform/logging/error-log.hpp"

namespace ember::infra::devices {

/** 接入设置的文件存取。 */
class JsonAttachmentStore final : public contracts::devices::AttachmentStore {
 public:
  /**
   * @param file 保存设置的文件；为空时不读也不写（测试用）。
   * @param errors 错误日志；为空时不记录。
   */
  JsonAttachmentStore(std::filesystem::path file, std::shared_ptr<platform::ErrorLog> errors);

  [[nodiscard]] contracts::devices::TapeAttachmentSetting load() override;
  bool save(const contracts::devices::TapeAttachmentSetting& tape, std::string& failure) override;

 private:
  void logError(const std::string& code, const std::string& message, const std::string& reason) const;

  std::filesystem::path file_;
  std::shared_ptr<platform::ErrorLog> errors_;
};

}  // namespace ember::infra::devices
