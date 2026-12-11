/*
 * ------------------------------------------------------------------------
 * 名称：mcp-record-tools.cpp
 * 说明：MCP 记录与分析类模拟器工具：emu_record（指令跟踪、寄存器读写、中断、CDL、调用记录）、
 *       emu_profile（子程序周期统计）、emu_events（PPU 与中断事件记录）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：记录文件由核心写在它的调试输出目录，结果里的 file 是完整路径，交给反汇编的 importRecord
 *       导入；统计与事件记录都由核心在机器运行时累计，get 不打断记录，stop 结束并返回最后的结果。
 *       进行中的跟踪与调用记录的种类记在工具里，read 与 stop 没有给 id 时按种类找到唯一的一个。
 * ------------------------------------------------------------------------
 */

#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 进行中的跟踪与调用记录：编号到种类。 */
struct RecordRegistry {
  std::mutex mutex;
  std::map<std::int64_t, std::string> kinds;
};

/** 对象里的整数字段；没有或不是数字时为 0。 */
std::int64_t intField(const json& object, const char* name) {
  const auto it = object.find(name);
  return it != object.end() && it->is_number() ? it->get<std::int64_t>() : 0;
}

/** 对象里的文字字段；没有或不是文字时为空文字。 */
std::string textField(const json& object, const char* name) {
  const auto it = object.find(name);
  return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/** 把结果里指定的字段复制出来；结果里没有的字段跳过。 */
void copyFields(const json& from, json& to, std::initializer_list<const char*> names) {
  for (const char* name : names) {
    if (const auto it = from.find(name); it != from.end()) to[name] = *it;
  }
}

/** 记录请求里可选的文件名与最大行数。 */
json recordExtras(const McpParams& params) {
  json extras = json::object();
  if (const auto file = params.optionalString("file")) extras["file"] = *file;
  if (const auto maxLines = params.optionalInteger("maxLines", 1, 1'000'000)) extras["maxLines"] = *maxLines;
  return extras;
}

McpToolResult cdlRecord(const ToolRequests& request, const McpParams& params, const std::string& action) {
  if (action == "read") throw shared::SchemaError("cdl 没有文字行可读，结束时取得文件");
  if (action == "start") {
    const auto started = request("inspector.cdlStart");
    return formatToolResult(json{{"kind", "cdl"}, {"started", true}, {"size", started.value("size", 0)}});
  }
  const auto stopped = request("inspector.cdlStop");
  const auto file = params.optionalString("file");
  const auto saved = request("inspector.cdlSave", file ? json{{"file", *file}} : json::object());
  json output{{"kind", "cdl"}, {"stopped", true}};
  copyFields(saved, output, {"file", "size"});
  copyFields(stopped, output, {"codeBytes", "dataBytes"});
  return formatToolResult(output);
}

McpToolResult startRecord(const ToolRequests& request, const McpParams& params, RecordRegistry& registry, const std::string& kind) {
  json body = recordExtras(params);
  std::string method;
  if (kind == "callLog") {
    const auto address = params.optionalAddress("address");
    if (!address) throw shared::SchemaError("调用记录要给 address（要记录的指令地址）");
    body["address"] = *address;
    if (const auto stackBytes = params.optionalInteger("stackBytes", 0, 32)) body["stackBytes"] = *stackBytes;
    if (const auto* ranges = params.find("ranges")) body["ranges"] = *ranges;
    if (const auto* skip = params.find("skip")) body["skip"] = *skip;
    method = "inspector.callLogStart";
  } else {
    body["kind"] = kind;
    if (kind == "instruction" && params.optionalBoolean("unique", false)) body["unique"] = true;
    if (params.optionalBoolean("ring", false)) body["ring"] = true;
    method = "inspector.traceStart";
  }
  const auto id = request(method, body).value("id", 0);
  {
    std::lock_guard lock(registry.mutex);
    registry.kinds[id] = kind;
  }
  return formatToolResult(json{{"kind", kind}, {"id", id}, {"started", true}});
}

McpToolResult readOrStopRecord(const ToolRequests& request, const McpParams& params, RecordRegistry& registry, const std::string& action, const std::string& kind) {
  std::int64_t id = 0;
  if (const auto given = params.optionalInteger("id", 1)) {
    id = *given;
  } else {
    std::lock_guard lock(registry.mutex);
    std::vector<std::int64_t> candidates;
    for (const auto& [key, recordKind] : registry.kinds) {
      if (recordKind == kind) candidates.push_back(key);
    }
    if (candidates.size() != 1) throw shared::SchemaError("要给 id（正在进行的 " + kind + " 记录有 " + std::to_string(candidates.size()) + " 个）");
    id = candidates.front();
  }

  if (action == "read") {
    json body{{"id", id}};
    if (const auto from = params.optionalInteger("from", 0)) body["from"] = *from;
    if (const auto maxLines = params.optionalInteger("maxLines", 1, 1'000'000)) body["maxLines"] = *maxLines;
    json output{{"kind", kind}, {"id", id}};
    output.update(request("inspector.traceRead", body));
    return formatToolResult(output);
  }
  const auto stopped = request(kind == "callLog" ? "inspector.callLogStop" : "inspector.traceStop", json{{"id", id}});
  {
    std::lock_guard lock(registry.mutex);
    registry.kinds.erase(id);
  }
  json output{{"kind", kind}, {"id", id}, {"stopped", true}};
  copyFields(stopped, output, {"file", "lines", "truncated"});
  return formatToolResult(output);
}

McpToolResult recordTool(const ToolRequests& request, const McpParams& params, RecordRegistry& registry) {
  const auto action = params.optionalEnum("action", {"start", "read", "stop"});
  const auto kind = params.optionalEnum("kind", {"instruction", "io", "irq", "cdl", "callLog"});
  if (!action || !kind) throw shared::SchemaError("要给 action（start、read、stop）与 kind（instruction、io、irq、cdl、callLog）");
  if (*kind == "cdl") return cdlRecord(request, params, *action);
  if (*action == "start") return startRecord(request, params, registry, *kind);
  return readOrStopRecord(request, params, registry, *action, *kind);
}

/** 把一项子程序统计写成一行。 */
std::string profileLine(const json& entry) {
  const auto kind = textField(entry, "kind");
  const auto where = kind == "root" ? std::string("root") : kind + " " + dollarHex(static_cast<std::uint64_t>(intField(entry, "address")), 4);
  return where + "  调用 " + std::to_string(intField(entry, "calls")) + " 次  含子程序 " + std::to_string(intField(entry, "inclusiveCycles")) + " 周期  不含子程序 " + std::to_string(intField(entry, "exclusiveCycles")) + " 周期";
}

McpToolResult profileTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"start", "get", "stop"}, "get");
  if (action == "start") {
    request("inspector.profilerStart");
    return formatToolResult(json{{"action", action}, {"started", true}});
  }
  const auto result = request(action == "stop" ? "inspector.profilerStop" : "inspector.profilerGet");
  json entries = json::array();
  std::string text;
  if (const auto it = result.find("entries"); it != result.end() && it->is_array()) {
    for (const auto& entry : *it) {
      json item = entry;
      if (textField(entry, "kind") == "root") item.erase("address");
      else item["address"] = dollarHex(static_cast<std::uint64_t>(intField(entry, "address")), 4);
      entries.push_back(std::move(item));
      if (!text.empty()) text += "\n";
      text += profileLine(entry);
    }
  }
  json output{{"action", action}, {"entries", std::move(entries)}, {"text", text}};
  copyFields(result, output, {"active", "totalCycles"});
  return formatToolResult(output);
}

/** 把一个事件写成一行。 */
std::string eventLine(const json& event) {
  const auto kind = textField(event, "kind");
  const auto place = "帧 " + std::to_string(intField(event, "frame")) + " 行 " + std::to_string(intField(event, "scanline")) + " 点 " + std::to_string(intField(event, "dot"));
  const auto address = static_cast<std::uint64_t>(intField(event, "address"));
  const auto pc = static_cast<std::uint64_t>(intField(event, "pc"));
  const bool access = kind == "read" || kind == "write";
  const auto detail = access ? kind + " " + dollarHex(address, 4) + "=" + dollarHex(static_cast<std::uint64_t>(intField(event, "value")), 2) + " 指令 " + dollarHex(pc, 4)
                             : kind + " 处理程序 " + dollarHex(address, 4) + " 返回 " + dollarHex(pc, 4);
  return place + "  " + detail + "  周期 " + std::to_string(intField(event, "cycles"));
}

McpToolResult eventsTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"start", "get", "stop"}, "get");
  const auto maxEvents = params.optionalInteger("maxEvents", 1, 1'000'000);
  if (action == "start") {
    request("inspector.eventsStart", maxEvents ? json{{"maxEvents", *maxEvents}} : json::object());
    return formatToolResult(json{{"action", action}, {"started", true}});
  }
  if (action == "stop") {
    request("inspector.eventsStop");
    return formatToolResult(json{{"action", action}, {"stopped", true}});
  }
  json body = json::object();
  if (const auto fromFrame = params.optionalInteger("fromFrame", 0)) body["fromFrame"] = *fromFrame;
  if (maxEvents) body["maxEvents"] = *maxEvents;
  const auto result = request("inspector.eventsGet", body);
  std::string text;
  std::size_t count = 0;
  if (const auto it = result.find("events"); it != result.end() && it->is_array()) {
    count = it->size();
    for (const auto& event : *it) {
      if (!text.empty()) text += "\n";
      text += eventLine(event);
    }
  }
  json output{{"action", action}, {"count", count}, {"text", text}};
  copyFields(result, output, {"active", "frame", "dropped"});
  return formatToolResult(output);
}

}  // namespace

std::vector<McpTool> buildRecordTools(const Dispatcher& dispatch) {
  const auto registry = std::make_shared<RecordRegistry>();
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_RECORD, dispatch, [registry](const ToolRequests& request, const McpParams& params) { return recordTool(request, params, *registry); }));
  tools.push_back(makeEmulatorTool(TOOL_PROFILE, dispatch, profileTool));
  tools.push_back(makeEmulatorTool(TOOL_EVENTS, dispatch, eventsTool));
  return tools;
}

}  // namespace ember::infra::debug
