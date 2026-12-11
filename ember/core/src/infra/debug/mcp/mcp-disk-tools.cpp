/*
 * ------------------------------------------------------------------------
 * 名称：mcp-disk-tools.cpp
 * 说明：MCP 磁盘镜像文件工具：emu_disk（列镜像、
 *       看镜像里的文件、导出到调试输出目录、从调试输出目录写回、
 *       删除、改名、新建文件夹、撤销）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：镜像用相对媒体库目录的路径指定，
 *       媒体库目录由用户在界面里设置；镜像里的路径可以写成数组，也可以写成
 *       用 / 分隔的文字。修改立即生效，镜像插在软驱里时改的是软驱里的盘片。
 * ------------------------------------------------------------------------
 */

#include <string>
#include <vector>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 把 a/b/c 拆成逐级名称；空串得到空数组（根目录）。 */
json splitPath(const std::string& text) {
  json result = json::array();
  std::string current;
  for (const char c : text) {
    if (c == '/' || c == '\\') {
      if (!current.empty()) result.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty()) result.push_back(current);
  return result;
}

/** 读镜像里的路径参数：数组或用 / 分隔的文字；required 为 true 时不能为空。 */
json entryPath(const McpParams& params, const char* name, bool required) {
  const json* value = params.find(name);
  if (value == nullptr) {
    if (required) throw shared::SchemaError(std::string("要给 ") + name);
    return json::array();
  }
  json result = json::array();
  if (value->is_string()) {
    result = splitPath(value->get<std::string>());
  } else if (value->is_array()) {
    for (const json& item : *value) {
      if (!item.is_string() || item.get<std::string>().empty()) throw shared::SchemaError(std::string(name) + " 的每一级都要是非空文字");
      result.push_back(item.get<std::string>());
    }
  } else {
    throw shared::SchemaError(std::string(name) + " 要是文字或文字数组");
  }
  if (required && result.empty()) throw shared::SchemaError(std::string(name) + " 不能为空");
  return result;
}

McpToolResult diskTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"images", "list", "export", "import", "delete", "rename", "mkdir", "undo"}, "images");
  if (action == "images") {
    return formatToolResult(request("filemanager.tree", json{{"directory", params.optionalString("directory").value_or("")}}));
  }
  const std::string image = params.requireString("image");
  if (action == "list") return formatToolResult(request("filemanager.list", json{{"image", image}, {"directory", entryPath(params, "directory", false)}}));
  if (action == "export") {
    return formatToolResult(request("filemanager.exportToOutput", json{{"image", image}, {"entry", entryPath(params, "entry", true)}, {"file", params.requireString("file")}}));
  }
  if (action == "import") {
    return formatToolResult(request("filemanager.importFromOutput", json{{"image", image},
                                                                          {"directory", entryPath(params, "directory", false)},
                                                                          {"name", params.requireString("name")},
                                                                          {"file", params.requireString("file")},
                                                                          {"replace", params.optionalBoolean("replace", false)}}));
  }
  if (action == "delete") return formatToolResult(request("filemanager.remove", json{{"image", image}, {"entries", json::array({entryPath(params, "entry", true)})}}));
  if (action == "rename") return formatToolResult(request("filemanager.rename", json{{"image", image}, {"entry", entryPath(params, "entry", true)}, {"name", params.requireString("name")}}));
  if (action == "mkdir") {
    return formatToolResult(request("filemanager.makeDirectory", json{{"image", image}, {"directory", entryPath(params, "directory", false)}, {"name", params.requireString("name")}}));
  }
  return formatToolResult(request("filemanager.undo", json{{"image", image}}));
}

}  // namespace

std::vector<McpTool> buildDiskTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_DISK, dispatch, diskTool));
  return tools;
}

}  // namespace ember::infra::debug
