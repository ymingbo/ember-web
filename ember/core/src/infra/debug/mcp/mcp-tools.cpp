/*
 * ------------------------------------------------------------------------
 * 名称：mcp-tools.cpp
 * 说明：调试服务 MCP 端点上工具的实现，见 mcp-tools.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-tools.hpp"

#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"

namespace ember::infra::debug {

nlohmann::json mcpText(std::string text) { return nlohmann::json{{"type", "text"}, {"text", std::move(text)}}; }

McpToolResult mcpFailure(std::string text) {
  McpToolResult result;
  result.content.push_back(mcpText(std::move(text)));
  result.isError = true;
  return result;
}

std::vector<McpTool> buildMcpTools(Dispatcher dispatch) { return buildEmulatorTools(dispatch); }

}  // namespace ember::infra::debug
