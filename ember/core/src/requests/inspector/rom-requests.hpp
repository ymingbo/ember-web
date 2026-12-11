/*
 * ------------------------------------------------------------------------
 * 名称：rom-requests.hpp
 * 说明：inspector 模块里 ROM 改写请求的登记：把 inspector.rom* 请求转给 ROM 改写服务。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>

#include "contracts/inspector/rom-service.hpp"
#include "platform/requests/request-router.hpp"

namespace ember::requests::inspector {

/** 登记 inspector 模块里 ROM 改写的请求。 */
void addRomRequests(platform::RequestRouter& router, std::shared_ptr<contracts::inspector::RomService> service);

}  // namespace ember::requests::inspector
