/*
 * ------------------------------------------------------------------------
 * 名称：tile-requests.hpp
 * 说明：inspector 模块里图块请求的登记：
 *       把 inspector.tilesExport、inspector.tilesImport 转给图块服务。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>

#include "contracts/inspector/tile-service.hpp"
#include "platform/requests/request-router.hpp"

namespace ember::requests::inspector {

/** 登记 inspector 模块里图块的请求。 */
void addTileRequests(platform::RequestRouter& router, std::shared_ptr<contracts::inspector::TileService> service);

}  // namespace ember::requests::inspector
