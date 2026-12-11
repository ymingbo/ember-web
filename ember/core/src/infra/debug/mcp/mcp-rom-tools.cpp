/*
 * ------------------------------------------------------------------------
 * 名称：mcp-rom-tools.cpp
 * 说明：MCP ROM 改写工具：emu_rom（看改动、改写 ROM、还原、存成 .nes、生成与应用 IPS/BPS 补丁）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：改动只在内存里的 ROM 副本，立即生效；原文件不会被改。
 * ------------------------------------------------------------------------
 */

#include <string>
#include <vector>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 写进 ROM 的默认空间：PRG。 */
constexpr const char* DEFAULT_ROM_SPACE = "cart.prg";

McpToolResult romTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"status", "write", "revert", "save", "makePatch", "applyPatch"}, "status");
  if (action == "status") return formatToolResult(request("inspector.romStatus"));
  if (action == "write") {
    json body{{"space", params.optionalString("space").value_or(DEFAULT_ROM_SPACE)}};
    if (const auto address = params.optionalAddress("address", 0xFFFFFFFF)) body["address"] = *address;
    const auto hex = params.optionalString("hex");
    const auto file = params.optionalString("file");
    if ((hex.has_value() && !hex->empty()) == (file.has_value() && !file->empty())) throw shared::SchemaError("write 要给 hex（十六进制字节）或 file（调试输出目录里的文件），二选一");
    if (file.has_value() && !file->empty()) {
      body["file"] = *file;
    } else {
      const auto bytes = parseHexBytes(*hex);
      if (bytes.empty() || bytes.size() > 65536) throw shared::SchemaError("hex 要有 1 到 65536 个字节");
      body["bytes"] = bytes;
    }
    return formatToolResult(request("inspector.romWrite", body));
  }
  if (action == "revert") {
    json body = json::object();
    if (const auto space = params.optionalString("space"); space.has_value() && !space->empty()) body["space"] = *space;
    return formatToolResult(request("inspector.romRevert", body));
  }
  const std::string file = params.requireString("file");
  if (action == "save") return formatToolResult(request("inspector.romSave", json{{"file", file}}));
  if (action == "makePatch") return formatToolResult(request("inspector.romPatchCreate", json{{"file", file}, {"format", params.enumOr("format", {"ips", "bps"}, "ips")}}));
  return formatToolResult(request("inspector.romPatchApply", json{{"file", file}}));
}

}  // namespace

std::vector<McpTool> buildRomTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_ROM, dispatch, romTool));
  return tools;
}

}  // namespace ember::infra::debug
