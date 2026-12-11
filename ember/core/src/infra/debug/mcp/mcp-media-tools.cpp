/*
 * ------------------------------------------------------------------------
 * 名称：mcp-media-tools.cpp
 * 说明：MCP 软驱与磁带类模拟器工具：emu_floppy（放入、取出、写回盘片，写保护，状态）、emu_tape（载入、
 *       播放、停止、取出、录音、定位，状态）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：路径由调用方给出，直接交给核心的请求；软驱与磁带机独立于主机，机器没有通电时也可以放入盘片、
 *       载入磁带；返回的是核心给出的驱动器或磁带机状态。
 * ------------------------------------------------------------------------
 */

#include <string>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 默认的软驱编号：软驱 A。 */
constexpr std::int64_t DEFAULT_DRIVE = 0;

McpToolResult floppyTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"status", "insert", "eject", "save", "writeProtect"}, "status");
  if (action == "status") return formatToolResult(request("media.floppyStatus"));

  const auto drive = params.optionalInteger("drive", 0, 3).value_or(DEFAULT_DRIVE);
  if (action == "insert") {
    return formatToolResult(request("media.floppyInsert", json{{"drive", drive}, {"path", params.requireString("path")}, {"writeProtected", params.optionalBoolean("writeProtected", false)}}));
  }
  if (action == "eject") return formatToolResult(request("media.floppyEject", json{{"drive", drive}}));
  if (action == "save") return formatToolResult(request("media.floppySave", json{{"drive", drive}}));
  if (params.find("writeProtected") == nullptr) throw shared::SchemaError("writeProtect 要给 writeProtected");
  return formatToolResult(request("media.floppyWriteProtect", json{{"drive", drive}, {"writeProtected", params.optionalBoolean("writeProtected", false)}}));
}

/** seek 的位置（秒）：非负数。 */
double seekPosition(const McpParams& params) {
  const auto* value = params.find("position");
  if (value == nullptr || !value->is_number() || value->get<double>() < 0) throw shared::SchemaError("seek 要给 position：不小于 0 的秒数");
  return value->get<double>();
}

McpToolResult tapeTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"status", "load", "play", "stop", "eject", "record", "seek"}, "status");
  if (action == "load") return formatToolResult(request("media.tapeLoad", json{{"path", params.requireString("path")}}));
  if (action == "record") return formatToolResult(request("media.tapeRecord", json{{"path", params.requireString("path")}}));
  if (action == "seek") return formatToolResult(request("media.tapeSeek", json{{"position", seekPosition(params)}}));
  if (action == "play") return formatToolResult(request("media.tapePlay"));
  if (action == "stop") return formatToolResult(request("media.tapeStop"));
  if (action == "eject") return formatToolResult(request("media.tapeEject"));
  return formatToolResult(request("media.tapeStatus"));
}

}  // namespace

std::vector<McpTool> buildMediaTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_FLOPPY, dispatch, floppyTool));
  tools.push_back(makeEmulatorTool(TOOL_TAPE, dispatch, tapeTool));
  return tools;
}

}  // namespace ember::infra::debug
