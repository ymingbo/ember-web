/*
 * ------------------------------------------------------------------------
 * 名称：mcp-tools.hpp
 * 说明：调试服务 MCP 端点上的工具：工具的定义、执行结果的格式，以及 mcp-emulator-tools.* 里的
 *       模拟器工具（固定的 34 个，不开放其他调试请求）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：工具只经 Dispatcher 调用核心的请求，与 WebSocket 连接共用同一套请求；
 *       工具的名称、说明与参数结构手写在这里，不由 Schema 生成。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "infra/debug/debug-session.hpp"
#include "platform/requests/cancellation.hpp"

namespace ember::infra::debug {

/** 工具一次执行的结果：内容项（文字、图片）与是否出错。 */
struct McpToolResult {
  std::vector<nlohmann::json> content;
  bool isError{false};
};

/** 一个 MCP 工具。 */
struct McpTool {
  std::string name;
  std::string description;
  /** 参数的 JSON Schema，必须是 object。 */
  nlohmann::json inputSchema;
  /** 执行工具；arguments 已确认是对象，出错时抛出核心的异常（CoreError、SchemaError）。 */
  std::function<McpToolResult(const nlohmann::json& arguments, const platform::CancellationToken& cancel)> call;
};

/** 文字内容项。 */
[[nodiscard]] nlohmann::json mcpText(std::string text);

/** 出错的结果：只有一条文字。 */
[[nodiscard]] McpToolResult mcpFailure(std::string text);

/**
 * 全部 MCP 工具：模拟器工具（emu_run、emu_inspect 等，见 mcp-emulator-tools.hpp），固定不变，
 * 没有按名字调用任意调试请求的通用工具。
 * @param dispatch 分发核心请求的函数。
 * @returns 工具清单。
 */
[[nodiscard]] std::vector<McpTool> buildMcpTools(Dispatcher dispatch);

}  // namespace ember::infra::debug
