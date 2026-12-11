/*
 * ------------------------------------------------------------------------
 * 名称：mcp-tile-tools.cpp
 * 说明：MCP 图块工具：emu_tiles（列出能看图块的空间与 bank、
 *       把内存里的图块导出成 PNG、从 PNG 导入）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：图片由核心渲染成 PNG，结果里 data 是二进制；导入的 PNG 要先放在调试输出目录。
 * ------------------------------------------------------------------------
 */

#include <span>
#include <string>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "platform/network/websocket.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 默认的 bank 大小：NES 图案表的 4 KiB。 */
constexpr std::int64_t DEFAULT_BANK_SIZE = 4096;

/** 导出与导入共用的格式参数。 */
void addFormat(json& body, const McpParams& params) {
  if (const auto format = params.optionalEnum("format", {"1bpp", "2bpp", "gb2bpp"})) body["format"] = *format;
  if (const auto width = params.optionalInteger("tileWidth", 8, 16)) body["tileWidth"] = *width;
  if (const auto height = params.optionalInteger("tileHeight", 8, 16)) body["tileHeight"] = *height;
  if (params.find("lsbFirst") != nullptr) body["lsbFirst"] = params.optionalBoolean("lsbFirst", false);
  if (const auto scale = params.optionalInteger("scale", 1, 16)) body["scale"] = *scale;
  if (const auto* palette = params.optionalArray("palette")) body["palette"] = *palette;
}

McpToolResult banksAction(const ToolRequests& request, const McpParams& params) {
  const auto bankSize = params.optionalInteger("bankSize", 256, 1'048'576).value_or(DEFAULT_BANK_SIZE);
  std::string lines;
  const auto spaces = request("inspector.listSpaces");
  if (const auto it = spaces.find("spaces"); it != spaces.end() && it->is_array()) {
    for (const json& space : *it) {
      const auto id = space.value("id", std::string());
      if (id != "ppu" && id != "cpu" && !id.starts_with("cart.") && !id.starts_with("chip.") && !id.starts_with("board.")) continue;
      const auto size = space.value("size", std::int64_t{0});
      if (!lines.empty()) lines += "\n";
      lines += id + "  " + std::to_string(size) + " 字节  " + (space.value("writable", false) ? "可写" : "只读") + "  按 " + std::to_string(bankSize) + " 字节分共 " + std::to_string((size + bankSize - 1) / bankSize) + " 个 bank  " + space.value("description", std::string());
    }
  }
  return formatToolResult(json{{"action", "banks"}, {"bankSize", bankSize}, {"text", lines}});
}

McpToolResult exportAction(const ToolRequests& request, const McpParams& params) {
  json body{{"space", params.optionalString("space").value_or("cart.chr")}};
  const auto bank = params.optionalInteger("bank", 0, 1'048'576);
  const auto bankSize = params.optionalInteger("bankSize", 256, 1'048'576).value_or(DEFAULT_BANK_SIZE);
  if (bank.has_value()) {
    body["address"] = *bank * bankSize;
    const auto banks = params.optionalInteger("banks", 1, 4096).value_or(1);
    body["length"] = banks * bankSize;
  } else {
    if (const auto address = params.optionalAddress("address", 0xFFFFFFFF)) body["address"] = *address;
    if (const auto length = params.optionalInteger("length", 1, 16'777'216)) body["length"] = *length;
  }
  if (const auto columns = params.optionalInteger("columns", 1, 256)) body["columns"] = *columns;
  addFormat(body, params);
  const auto file = params.optionalString("file");
  if (file && !file->empty()) body["file"] = *file;
  const bool inlineImage = params.optionalBoolean("inline", true);

  const auto result = request("inspector.tilesExport", body);
  json summary = json::object();
  for (const char* name : {"width", "height", "tiles", "length", "file"}) {
    if (const auto it = result.find(name); it != result.end()) summary[name] = *it;
  }
  summary["action"] = "export";
  summary["space"] = body["space"];
  const auto image = binaryData(result);
  auto output = formatToolResult(summary);
  if (inlineImage && !image.empty()) {
    output.content.push_back({{"type", "image"}, {"data", platform::websocket::base64Encode(std::span<const std::uint8_t>(image.data(), image.size()))}, {"mimeType", "image/png"}});
  }
  return output;
}

McpToolResult importAction(const ToolRequests& request, const McpParams& params) {
  json body{{"space", params.optionalString("space").value_or("cart.chr")}, {"file", params.requireString("file")}};
  const auto bank = params.optionalInteger("bank", 0, 1'048'576);
  const auto bankSize = params.optionalInteger("bankSize", 256, 1'048'576).value_or(DEFAULT_BANK_SIZE);
  if (bank.has_value()) {
    body["address"] = *bank * bankSize;
  } else if (const auto address = params.optionalAddress("address", 0xFFFFFFFF)) {
    body["address"] = *address;
  }
  addFormat(body, params);
  json result = request("inspector.tilesImport", body);
  result["action"] = "import";
  result["space"] = body["space"];
  return formatToolResult(result);
}

McpToolResult tilesTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"banks", "export", "import"}, "banks");
  if (action == "banks") return banksAction(request, params);
  if (action == "export") return exportAction(request, params);
  return importAction(request, params);
}

}  // namespace

std::vector<McpTool> buildTileTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_TILES, dispatch, tilesTool));
  return tools;
}

}  // namespace ember::infra::debug
