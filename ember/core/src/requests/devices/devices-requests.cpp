/*
 * ------------------------------------------------------------------------
 * 名称：devices-requests.cpp
 * 说明：devices 模块的请求登记实现：校验参数，交给设备接入服务。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "requests/devices/devices-requests.hpp"

#include "contracts/devices/generated/devices.hpp"

namespace ember::requests::devices {

namespace contract = ::ember::contracts::devices;

void addDevicesRequests(platform::RequestRouter& router, std::shared_ptr<contract::DeviceService> service) {
  router.add("devices", contract::DEVICES_GET_ATTACHMENTS_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseDevicesGetAttachmentsParams(params, "params"));
    return nlohmann::json(service->getAttachments());
  });
  router.add("devices", contract::DEVICES_SET_ATTACHMENT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseDevicesSetAttachmentParams(params, "params");
    return nlohmann::json(service->setAttachment(parsed));
  });
  router.add("devices", contract::DEVICES_LIST_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseDevicesListParams(params, "params");
    return nlohmann::json(service->list(parsed));
  });
}

}  // namespace ember::requests::devices
