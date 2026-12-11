/*
 * ------------------------------------------------------------------------
 * 名称：mcp-load-tools.cpp
 * 说明：MCP 状态与载入类模拟器工具：emu_status（运行状态）、emu_load（装入卡带或整机、放入磁盘
 *       镜像、预览 NES 文件头）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：路径由调用方给出，直接交给核心的请求；装入后机器保持暂停（resume 为 false），不运行。
 * ------------------------------------------------------------------------
 */

#include <optional>
#include <string>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 放入的软驱编号。 */
constexpr int FLOPPY_DRIVE = 0;

McpToolResult statusTool(const ToolRequests& request, const McpParams&) { return formatToolResult(request("runtime.status")); }

McpToolResult previewFile(const ToolRequests& request, const McpParams& params, const std::optional<std::string>& file) {
  if (!file) throw shared::SchemaError("preview 要给 file");
  if (params.find("machine") || params.find("firmware") || params.find("diskImage") || params.find("familyKeyboard")) {
    throw shared::SchemaError("preview 只能与 file 一起给，不要再给 machine、firmware、diskImage、familyKeyboard");
  }
  return formatToolResult(request("cartridges.parseHeader", json{{"path", *file}}));
}

McpToolResult loadTool(const ToolRequests& request, const McpParams& params) {
  const auto file = params.optionalString("file");
  const auto machine = params.optionalString("machine");
  const auto firmware = params.optionalString("firmware");
  const auto diskImage = params.optionalString("diskImage");
  if (params.optionalBoolean("preview", false)) return previewFile(request, params, file);

  if (file.has_value() == machine.has_value()) throw shared::SchemaError("要给 file（卡带）或 machine（整机机型）二者之一");
  if (firmware && !machine) throw shared::SchemaError("firmware 只能与 machine 一起给");
  const bool powerOn = params.optionalBoolean("powerOn", true);

  if (params.find("familyKeyboard")) request("input.setFamilyKeyboard", json{{"connected", params.optionalBoolean("familyKeyboard", false)}});
  if (file) {
    request("cartridges.load", json{{"path", *file}, {"powerOn", powerOn}, {"resume", false}});
  } else if (firmware) {
    request("machines.bootWithRom", json{{"machine", *machine}, {"path", *firmware}, {"powerOn", powerOn}, {"resume", false}});
  } else {
    request("machines.boot", json{{"machine", *machine}, {"powerOn", powerOn}, {"resume", false}});
  }
  if (diskImage) request("media.floppyInsert", json{{"drive", FLOPPY_DRIVE}, {"path", *diskImage}});
  return formatToolResult(request("runtime.status"));
}

}  // namespace

std::vector<McpTool> buildLoadTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_STATUS, dispatch, statusTool));
  tools.push_back(makeEmulatorTool(TOOL_LOAD, dispatch, loadTool));
  return tools;
}

}  // namespace ember::infra::debug
