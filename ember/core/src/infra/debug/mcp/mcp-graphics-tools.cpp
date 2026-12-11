/*
 * ------------------------------------------------------------------------
 * 名称：mcp-graphics-tools.cpp
 * 说明：MCP 图形与声音类模拟器工具：emu_ppu（把 PPU 的内容画成图片）、
 *       emu_audio（声道状态、静音、录音）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：图片由核心渲染成 PNG，结果里 data 是二进制；录音文件由核心写在调试输出目录。
 * ------------------------------------------------------------------------
 */

#include <span>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "platform/network/websocket.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

McpToolResult ppuTool(const ToolRequests& request, const McpParams& params) {
  const auto view = params.optionalEnum("view", {"patternTables", "nameTables", "sprites", "palette"});
  if (!view) throw shared::SchemaError("要给 view（patternTables、nameTables、sprites、palette）");
  json body{{"view", *view}};
  if (const auto palette = params.optionalInteger("palette", 0, 7)) body["palette"] = *palette;
  if (const auto scale = params.optionalInteger("scale", 1, 8)) body["scale"] = *scale;
  const auto file = params.optionalString("file");
  if (file && !file->empty()) body["file"] = *file;
  const bool inlineImage = params.optionalBoolean("inline", true);

  const auto result = request("inspector.ppuView", body);
  json summary = json::object();
  for (const char* name : {"view", "width", "height", "scale", "file", "text"}) {
    if (const auto it = result.find(name); it != result.end()) summary[name] = *it;
  }
  const auto image = binaryData(result);
  auto output = formatToolResult(summary);
  if (inlineImage && !image.empty()) {
    output.content.push_back({{"type", "image"}, {"data", platform::websocket::base64Encode(std::span<const std::uint8_t>(image.data(), image.size()))}, {"mimeType", "image/png"}});
  }
  return output;
}

/** 各声道写成一行。 */
std::string channelLine(const json& channel) {
  const std::string name = channel.value("name", "");
  const auto period = channel.value("period", 0);
  return name + "  " + (channel.value("active", false) ? "发声" : "无声") + "  周期 " + std::to_string(period) + "  电平 " + std::to_string(channel.value("output", 0)) + (channel.value("muted", false) ? "  已静音" : "");
}

/** 取各声道的状态。 */
json readChannels(const ToolRequests& request) { return request("inspector.audioChannels").value("channels", json::array()); }

McpToolResult audioTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"channels", "mute", "record", "stop"}, "channels");
  if (action == "record") {
    json body = json::object();
    if (const auto seconds = params.optionalInteger("maxSeconds", 1, 600)) body["maxSeconds"] = *seconds;
    request("inspector.audioRecordStart", body);
    return formatToolResult(json{{"action", action}, {"started", true}});
  }
  if (action == "stop") {
    const auto file = params.optionalString("file");
    if (!file || file->empty()) throw shared::SchemaError("结束录音要给 file（WAV 文件名）");
    const auto result = request("inspector.audioRecordStop", json{{"file", *file}});
    json output{{"action", action}};
    for (const char* name : {"file", "sampleRate", "samples", "truncated"}) {
      if (const auto it = result.find(name); it != result.end()) output[name] = *it;
    }
    if (result.contains("sampleRate") && result.value("sampleRate", 0) > 0) output["seconds"] = static_cast<double>(result.value("samples", 0)) / result.value("sampleRate", 1);
    return formatToolResult(output);
  }
  if (action == "mute") {
    const auto* names = params.optionalArray("channels");
    if (names == nullptr) throw shared::SchemaError("静音要给 channels（要静音的声道名数组，空数组恢复全部发声）");
    const auto channels = readChannels(request);
    std::uint32_t mask = 0;
    for (const auto& item : *names) {
      bool found = false;
      for (std::size_t index = 0; index < channels.size(); ++index) {
        if (item.is_string() && channels[index].value("name", "") == item.get<std::string>()) {
          mask |= 1U << index;
          found = true;
        }
      }
      if (!found) throw shared::SchemaError("没有这个声道：" + (item.is_string() ? item.get<std::string>() : item.dump()));
    }
    request("inspector.audioMute", json{{"mask", mask}});
  }
  std::string text;
  for (const auto& channel : readChannels(request)) {
    if (!text.empty()) text += "\n";
    text += channelLine(channel);
  }
  return formatToolResult(json{{"action", action}, {"text", text}});
}

}  // namespace

std::vector<McpTool> buildGraphicsTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_PPU, dispatch, ppuTool));
  tools.push_back(makeEmulatorTool(TOOL_AUDIO, dispatch, audioTool));
  return tools;
}

}  // namespace ember::infra::debug
