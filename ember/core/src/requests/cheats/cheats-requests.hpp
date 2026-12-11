/*
 * ------------------------------------------------------------------------
 * 名称：cheats-requests.hpp
 * 说明：cheats 模块的请求登记：把 cheats.* 请求转给金手指服务。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>

#include "contracts/cheats/cheat-service.hpp"
#include "platform/requests/request-router.hpp"

namespace ember::requests::cheats {

/** 登记 cheats 模块的请求。 */
void addCheatsRequests(platform::RequestRouter& router, std::shared_ptr<contracts::cheats::CheatService> service);

}  // namespace ember::requests::cheats
