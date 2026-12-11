/*
 * ------------------------------------------------------------------------
 * 名称：mcp-endpoint.hpp
 * 说明：调试服务上的 MCP 端点（Streamable HTTP，路径 /mcp）：把一个 HTTP 请求当作 MCP 的
 *       JSON-RPC 报文处理（initialize、ping、tools/list、tools/call），生成要回的 HTTP 响应；
 *       不碰网络，便于测试。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：每个请求回一个响应（Content-Type: application/json），不开 SSE 流，GET 与 DELETE 回 405；
 *       服务端无状态，不发会话编号；请求里的 MCP-Protocol-Version 头按支持的版本检查；
 *       Host 与 Origin 由调用方先检查。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "infra/debug/mcp/mcp-tools.hpp"
#include "platform/logging/error-log.hpp"
#include "platform/network/websocket.hpp"
#include "platform/requests/cancellation.hpp"

namespace ember::infra::debug {

/** MCP 端点要回的 HTTP 响应。 */
struct McpHttpResponse {
  int status{200};
  std::string contentType;
  std::string body;
  /** 另外要加的头字段。 */
  std::vector<std::pair<std::string, std::string>> headers;
};

/** MCP 端点的参数。 */
struct McpOptions {
  std::string serverName{"ember"};
  std::string serverTitle;
  std::string serverVersion;
  /** 握手时给客户端的使用说明；为空时不给。 */
  std::string instructions;
  /** 错误日志，可以为空。 */
  std::shared_ptr<platform::ErrorLog> errors;
};

/** MCP 端点。 */
class McpEndpoint {
 public:
  /**
   * @param options 参数。
   * @param tools 对外提供的工具。
   */
  McpEndpoint(McpOptions options, std::vector<McpTool> tools);

  /**
   * 处理端点上的一个 HTTP 请求。
   * @param request 请求头。
   * @param body 请求内容。
   * @param cancel 取消标记；服务停止时被取消，工具应尽快结束。
   * @returns 要回的响应。
   */
  [[nodiscard]] McpHttpResponse handle(const platform::websocket::HttpRequest& request, std::string_view body, const platform::CancellationToken& cancel) const;

 private:
  nlohmann::json dispatch(const std::string& method, const nlohmann::json& params, const platform::CancellationToken& cancel) const;
  nlohmann::json initialize(const nlohmann::json& params) const;
  nlohmann::json listTools() const;
  nlohmann::json callTool(const nlohmann::json& params, const platform::CancellationToken& cancel) const;

  McpOptions options_;
  std::vector<McpTool> tools_;
};

}  // namespace ember::infra::debug
