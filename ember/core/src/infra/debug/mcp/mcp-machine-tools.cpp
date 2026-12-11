/*
 * ------------------------------------------------------------------------
 * 名称：mcp-machine-tools.cpp
 * 说明：MCP 电源、存档与录像类模拟器工具：emu_power（通电、断电、软硬复位）、
 *       emu_state（内存存档、读档，以及存成文件与读文件）、emu_movie（输入录像的录制与回放）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：通电后保持暂停（resume 为 false），不运行；返回都是操作之后的运行状态。
 * ------------------------------------------------------------------------
 */

#include <string>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 存档名的最大长度，与核心的存档请求一致。 */
constexpr std::size_t MAX_STATE_NAME = 64;

McpToolResult powerTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.optionalEnum("action", {"on", "off", "reset"});
  if (!action) throw shared::SchemaError("要给 action：on、off、reset");
  if (*action != "reset" && (params.find("kind") || params.find("holdKeys"))) throw shared::SchemaError("kind、holdKeys 只能用于 reset");

  if (*action == "on") {
    request("runtime.powerOn", json{{"resume", false}});
  } else if (*action == "off") {
    request("runtime.powerOff");
  } else {
    const auto kind = params.optionalEnum("kind", {"soft", "hard"});
    if (!kind) throw shared::SchemaError("reset 要给 kind：soft、hard");
    json body{{"kind", *kind}};
    if (const auto* keys = params.optionalArray("holdKeys")) {
      if (*kind == "hard") throw shared::SchemaError("硬复位不能带 holdKeys");
      body["holdKeys"] = *keys;
    }
    request("runtime.reset", body);
  }
  return formatToolResult(request("runtime.status"));
}

McpToolResult stateTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.optionalEnum("action", {"save", "load", "export", "import"});
  if (!action) throw shared::SchemaError("要给 action：save、load、export、import");
  if (*action == "export" || *action == "import") {
    if (params.find("name")) throw shared::SchemaError("name 只能用于 save、load");
    const auto file = params.requireString("file");
    const json result = request(*action == "export" ? "states.export" : "states.import", json{{"file", file}});
    return *action == "export" ? formatToolResult(result) : formatToolResult(request("runtime.status"));
  }
  if (params.find("file")) throw shared::SchemaError("file 只能用于 export、import");
  const auto name = params.requireString("name");
  if (name.size() > MAX_STATE_NAME) throw shared::SchemaError("name 最多 64 个字符");
  request(*action == "save" ? "runtime.saveState" : "runtime.loadState", json{{"name", name}});
  return formatToolResult(request("runtime.status"));
}

McpToolResult movieTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"record", "stop", "play", "status", "save", "load"}, "status");
  const bool restartAction = action == "record" || action == "play";
  const bool fileAction = action == "save" || action == "load";
  if (!restartAction && params.find("restart")) throw shared::SchemaError("restart 只能用于 record、play");
  if (!fileAction && params.find("file")) throw shared::SchemaError("file 只能用于 save、load");
  json body = json::object();
  if (restartAction) body["restart"] = params.optionalBoolean("restart", false);
  if (fileAction) body["file"] = params.requireString("file");
  const char* name = "inspector.movieStatus";
  if (action == "record") name = "inspector.movieRecord";
  else if (action == "stop") name = "inspector.movieStop";
  else if (action == "play") name = "inspector.moviePlay";
  else if (action == "save") name = "inspector.movieSave";
  else if (action == "load") name = "inspector.movieLoad";
  const json result = request(name, body);
  return formatToolResult(result.value("movie", json::object()));
}

}  // namespace

std::vector<McpTool> buildMachineTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_POWER, dispatch, powerTool));
  tools.push_back(makeEmulatorTool(TOOL_STATE, dispatch, stateTool));
  tools.push_back(makeEmulatorTool(TOOL_MOVIE, dispatch, movieTool));
  return tools;
}

}  // namespace ember::infra::debug
