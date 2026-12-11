/*
 * ------------------------------------------------------------------------
 * 名称：json-attachment-store.cpp
 * 说明：接入设置的文件存取的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "infra/devices/json-attachment-store.hpp"

#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "shared/i18n/i18n.hpp"



namespace ember::infra::devices {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace {

namespace api = contracts::devices;
namespace fs = std::filesystem;

/** 文件格式的版本。 */
constexpr int FILE_VERSION = 1;

/** 默认设置：虚拟磁带机。 */
api::TapeAttachmentSetting defaultSetting() {
  api::TapeAttachmentSetting setting;
  setting.source = "virtual";
  return setting;
}

}  // namespace

JsonAttachmentStore::JsonAttachmentStore(fs::path file, std::shared_ptr<platform::ErrorLog> errors) : file_(std::move(file)), errors_(std::move(errors)) {}

api::TapeAttachmentSetting JsonAttachmentStore::load() {
  if (file_.empty()) return defaultSetting();
  std::error_code error;
  if (!fs::exists(file_, error)) return defaultSetting();
  std::ifstream stream(file_, std::ios::binary);
  if (!stream) {
    logError("devices.fileUnreadable", tr("无法读取设备接入设置文件，已使用默认设置"), error.message());
    return defaultSetting();
  }
  const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  const auto document = nlohmann::json::parse(text, nullptr, false);
  if (!document.is_object() || document.value("version", 0) != FILE_VERSION || !document.contains("tape")) {
    logError("devices.fileInvalid", tr("设备接入设置文件的格式不对，已使用默认设置"), "");
    return defaultSetting();
  }
  try {
    return api::parseTapeAttachmentSetting(document["tape"], "tape");
  } catch (const std::exception& exception) {
    logError("devices.fileInvalid", tr("设备接入设置文件里的设置不合格，已使用默认设置"), exception.what());
    return defaultSetting();
  }
}

bool JsonAttachmentStore::save(const api::TapeAttachmentSetting& tape, std::string& failure) {
  if (file_.empty()) return true;
  const nlohmann::json document = {{"version", FILE_VERSION}, {"tape", nlohmann::json(tape)}};
  try {
    std::error_code error;
    fs::create_directories(file_.parent_path(), error);
    if (error) throw std::runtime_error(trf("无法创建目录：{message}", {{"message", error.message()}}));
    fs::path temporary = file_;
    temporary += ".tmp";
    {
      std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
      const std::string text = document.dump(2);
      stream.write(text.data(), static_cast<std::streamsize>(text.size()));
      stream.flush();
      if (!stream) throw std::runtime_error(tr("无法写入临时文件"));
    }
    fs::rename(temporary, file_, error);
    if (error) {
      fs::remove(temporary, error);
      throw std::runtime_error(tr("无法替换设备接入设置文件"));
    }
  } catch (const std::exception& exception) {
    failure = exception.what();
    logError("devices.saveFailed", tr("无法保存设备接入设置，设置只在本次运行里有效"), failure);
    return false;
  }
  return true;
}

void JsonAttachmentStore::logError(const std::string& code, const std::string& message, const std::string& reason) const {
  if (errors_ == nullptr) return;
  errors_->write({"devices", code, message, {{"reason", reason}}});
}

}  // namespace ember::infra::devices
