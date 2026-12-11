/*
 * ------------------------------------------------------------------------
 * 名称：states-requests.hpp
 * 说明：states 模块的请求登记：把 states.* 请求转给即时存档服务。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>

#include "contracts/states/state-service.hpp"
#include "platform/requests/request-router.hpp"

namespace ember::requests::states {

/** 登记 states 模块的请求。 */
void addStatesRequests(platform::RequestRouter& router, std::shared_ptr<contracts::states::StateService> service);

}  // namespace ember::requests::states
