/*
 * ------------------------------------------------------------------------
 * 名称：devices-requests.hpp
 * 说明：devices 模块的请求登记：把 devices.* 请求名映射到设备接入服务的方法。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>

#include "contracts/devices/device-service.hpp"
#include "platform/requests/request-router.hpp"

namespace ember::requests::devices {

/** 登记 devices 模块的请求：读取与替换接入设置、列出可用的声音设备。 */
void addDevicesRequests(platform::RequestRouter& router, std::shared_ptr<contracts::devices::DeviceService> service);

}  // namespace ember::requests::devices
