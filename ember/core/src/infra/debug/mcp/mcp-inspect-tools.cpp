/*
 * ------------------------------------------------------------------------
 * 名称：mcp-inspect-tools.cpp
 * 说明：MCP 检查类模拟器工具：emu_inspect（状态、内存读写、反汇编、地址解析、调用栈、调色板）与
 *       emu_screen（截图）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：内存读写与寄存器修改只在这里；截图的 file 只是文件名，由核心写在调试输出目录。
 * ------------------------------------------------------------------------
 */

#include <algorithm>
#include <span>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "platform/network/websocket.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 一次最多读出的内存字节数。 */
constexpr std::int64_t MAX_READ = 4096;

/** 每行显示的字节数。 */
constexpr std::size_t ROW_BYTES = 16;

/** 调色板每行显示的颜色数。 */
constexpr std::size_t PALETTE_ROW_COLORS = 8;

/** 文字右边补空格到指定的字符数。 */
std::string padEnd(std::string text, std::size_t width) {
  if (text.size() < width) text.append(width - text.size(), ' ');
  return text;
}

/** 把字节写成每行 16 个的十六进制与字符视图。 */
std::string hexDump(const std::vector<std::uint8_t>& data, std::uint32_t address) {
  std::string text;
  for (std::size_t offset = 0; offset < data.size(); offset += ROW_BYTES) {
    const auto end = std::min(offset + ROW_BYTES, data.size());
    std::string cells;
    std::string characters;
    for (std::size_t i = offset; i < end; ++i) {
      const auto column = i - offset;
      if (column > 0) cells += column % 8 == 0 ? "  " : " ";
      cells += hexText(data[i], 2);
      characters += data[i] >= 0x20 && data[i] <= 0x7E ? static_cast<char>(data[i]) : '.';
    }
    if (!text.empty()) text += "\n";
    text += hexText(address + offset, 4) + "  " + padEnd(cells, ROW_BYTES * 3) + " |" + characters + "|";
  }
  return text;
}

/** 把调色板（每项 4 个字节 R、G、B、A）写成每行 8 个颜色的文字：“编号=#RRGGBB”。 */
std::string paletteText(const std::vector<std::uint8_t>& data) {
  std::vector<std::string> cells;
  for (std::size_t index = 0; index + 3 < data.size(); index += 4) {
    cells.push_back(hexText(index / 4, 2) + "=#" + hexText(data[index], 2) + hexText(data[index + 1], 2) + hexText(data[index + 2], 2));
  }
  std::string text;
  for (std::size_t offset = 0; offset < cells.size(); offset += PALETTE_ROW_COLORS) {
    if (!text.empty()) text += "\n";
    const auto end = std::min(offset + PALETTE_ROW_COLORS, cells.size());
    for (std::size_t i = offset; i < end; ++i) text += (i > offset ? " " : "") + cells[i];
  }
  return text;
}

/** 必填的地址参数。 */
std::uint32_t requiredAddress(const McpParams& params, std::uint32_t maxValue) {
  const auto* value = params.find("address");
  if (value == nullptr) throw shared::SchemaError(std::string("address 必须是") + (maxValue > 0xFFFF ? "地址" : "16 位地址") + "（整数或十六进制文字，如 \"$C000\"）");
  return mcpToAddress(*value, "address", maxValue);
}

/** 字节数组：每项必须是 0 到 255 的整数。 */
void checkBytes(const json& bytes) {
  const bool valid = std::ranges::all_of(bytes, [](const json& item) { return item.is_number_integer() && item.get<std::int64_t>() >= 0 && item.get<std::int64_t>() <= 255; });
  if (!valid) throw shared::SchemaError("bytes 里每项必须是 0 到 255 的整数");
}

McpToolResult inspectTool(const ToolRequests& request, const McpParams& params) {
  const auto what = params.optionalEnum("what", {"state", "memory", "write", "disassemble", "resolve", "spaces", "setState", "callStack", "palette"});
  if (!what) throw shared::SchemaError("要给 what：state、memory、write、disassemble、resolve、spaces、setState、callStack、palette");
  const auto space = params.optionalString("space").value_or("cpu");

  if (*what == "state") {
    json body = json::object();
    if (const auto module = params.optionalString("module")) body["module"] = *module;
    return formatToolResult(request("inspector.getState", body));
  }
  if (*what == "memory") {
    const auto address = requiredAddress(params, 0xFFFFFFFF);
    const auto length = params.optionalInteger("length", 1, MAX_READ).value_or(64);
    const auto result = request("inspector.readMemory", json{{"space", space}, {"address", address}, {"length", length}});
    json output{{"space", space}, {"address", address}, {"length", result.value("length", 0)}, {"text", hexDump(binaryData(result), address)}};
    return formatToolResult(output);
  }
  if (*what == "write") {
    const auto* bytes = params.optionalArray("bytes");
    if (bytes == nullptr || bytes->empty()) throw shared::SchemaError("写内存要给 bytes（字节数组）");
    checkBytes(*bytes);
    return formatToolResult(request("inspector.writeMemory", json{{"space", space}, {"address", requiredAddress(params, 0xFFFFFFFF)}, {"bytes", *bytes}}));
  }
  if (*what == "disassemble") {
    const auto address = requiredAddress(params, 0xFFFF);
    const auto count = params.optionalInteger("count", 1, 256).value_or(16);
    const auto result = request("inspector.disassemble", json{{"address", address}, {"count", count}});
    std::string text;
    json instructions = json::array();
    if (const auto it = result.find("instructions"); it != result.end() && it->is_array()) {
      instructions = *it;
      for (const auto& item : instructions) {
        if (!text.empty()) text += "\n";
        text += hexText(item.value("address", 0), 4) + "  " + padEnd(item.value("bytes", std::string()), 8) + "  " + item.value("text", std::string()) + (item.value("unofficial", false) ? "  ; 非官方指令" : "");
      }
    }
    return formatToolResult(json{{"instructions", std::move(instructions)}, {"text", text}});
  }
  if (*what == "resolve") {
    const auto bus = params.enumOr("space", {"cpu", "ppu"}, "cpu");
    return formatToolResult(request("inspector.resolve", json{{"space", bus}, {"address", requiredAddress(params, 0xFFFF)}}));
  }
  if (*what == "spaces") return formatToolResult(request("inspector.listSpaces"));
  if (*what == "callStack") return formatToolResult(request("inspector.callStack"));
  if (*what == "palette") {
    const auto result = request("inspector.getPalette");
    return formatToolResult(json{{"count", result.value("count", 0)}, {"text", paletteText(binaryData(result))}});
  }
  const auto* fields = params.optionalArray("fields");
  if (fields == nullptr || fields->empty()) throw shared::SchemaError("修改状态要给 fields：[{ name, value }]");
  return formatToolResult(request("inspector.setState", json{{"module", params.optionalString("module").value_or("cpu")}, {"fields", *fields}}));
}

/** 截图结果里的尺寸等字段。 */
void copyImageFields(const json& from, json& to) {
  for (const char* name : {"format", "width", "height", "byteLength", "file"}) {
    if (const auto it = from.find(name); it != from.end()) to[name] = *it;
  }
}

McpToolResult screenshotTool(const ToolRequests& request, const McpParams& params) {
  const auto file = params.optionalString("file");
  const bool inlineImage = params.optionalBoolean("inline", true);

  json summary = json::object();
  std::vector<std::uint8_t> image;
  if (file) copyImageFields(request("output.screenshot", json{{"format", "png"}, {"file", *file}}), summary);
  if (!file || inlineImage) {
    const auto shot = request("output.screenshot", json{{"format", "png"}});
    if (!file) copyImageFields(shot, summary);
    image = binaryData(shot);
  }

  auto result = formatToolResult(summary);
  if (inlineImage && !image.empty()) {
    result.content.push_back({{"type", "image"}, {"data", platform::websocket::base64Encode(std::span<const std::uint8_t>(image.data(), image.size()))}, {"mimeType", "image/png"}});
  }
  return result;
}

}  // namespace

std::vector<McpTool> buildInspectTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_INSPECT, dispatch, inspectTool));
  tools.push_back(makeEmulatorTool(TOOL_SCREEN, dispatch, screenshotTool));
  return tools;
}

}  // namespace ember::infra::debug
