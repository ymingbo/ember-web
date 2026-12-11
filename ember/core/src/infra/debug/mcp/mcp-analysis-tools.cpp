/*
 * ------------------------------------------------------------------------
 * 名称：mcp-analysis-tools.cpp
 * 说明：MCP 分析类模拟器工具：emu_access（访问记录：
 *       谁读写了这个地址）、emu_eval（表达式求值）、emu_watch（监视表达式）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：访问记录由核心在机器运行时累计；表达式由核心求值（写法同断点条件）；
 *       监视项只记在工具里，每次 list 一起求值，
 *       与上一次 list 的值比较。
 * ------------------------------------------------------------------------
 */

#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

std::int64_t intField(const json& object, const char* name) {
  const auto it = object.find(name);
  return it != object.end() && it->is_number() ? it->get<std::int64_t>() : 0;
}

/** 值写成“十进制（$十六进制）”；负数与超过 32 位的只写十进制。 */
std::string valueText(std::int64_t value) {
  if (value < 0 || value > 0xFFFFFFFFLL) return std::to_string(value);
  return std::to_string(value) + "（" + dollarHex(static_cast<std::uint64_t>(value), value > 0xFFFF ? 8 : (value > 0xFF ? 4 : 2)) + "）";
}

// ------------------------------------------------------------------ emu_access

std::string accessLine(const json& entry) {
  const bool write = entry.value("kind", "") == "write";
  const auto low = static_cast<std::uint64_t>(intField(entry, "minAddress"));
  const auto high = static_cast<std::uint64_t>(intField(entry, "maxAddress"));
  const std::string place = low == high ? dollarHex(low, 4) : dollarHex(low, 4) + "-" + dollarHex(high, 4);
  return std::string(write ? "写" : "读") + "  指令 " + dollarHex(static_cast<std::uint64_t>(intField(entry, "pc")), 4) + "  地址 " + place + "  共 " + std::to_string(intField(entry, "count")) + " 次  最近的值 " +
         dollarHex(static_cast<std::uint64_t>(intField(entry, "value")), 2) + "  周期 " + std::to_string(intField(entry, "cycles"));
}

McpToolResult accessTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"start", "get", "stop"}, "get");
  if (action == "start") {
    const auto address = params.optionalAddress("address");
    if (!address) throw shared::SchemaError("开始访问记录要给 address（要记录的地址）");
    json body{{"address", *address}};
    if (const auto end = params.optionalAddress("endAddress")) body["endAddress"] = *end;
    if (params.find("reads") != nullptr) body["reads"] = params.optionalBoolean("reads", true);
    if (params.find("writes") != nullptr) body["writes"] = params.optionalBoolean("writes", true);
    if (const auto maxEntries = params.optionalInteger("maxEntries", 1, 65536)) body["maxEntries"] = *maxEntries;
    request("inspector.accessStart", body);
    return formatToolResult(json{{"action", action}, {"started", true}});
  }
  if (action == "stop") {
    request("inspector.accessStop");
    return formatToolResult(json{{"action", action}, {"stopped", true}});
  }
  const auto result = request("inspector.accessGet");
  std::string text;
  std::size_t count = 0;
  if (const auto it = result.find("entries"); it != result.end() && it->is_array()) {
    count = it->size();
    for (const auto& entry : *it) {
      if (!text.empty()) text += "\n";
      text += accessLine(entry);
    }
  }
  return formatToolResult(json{{"action", action}, {"active", result.value("active", false)}, {"total", result.value("total", 0)}, {"dropped", result.value("dropped", 0)}, {"count", count}, {"text", text}});
}

// ------------------------------------------------------------------ emu_eval

/** 求一批表达式，每个写成一行；某个出错写在它自己那一行。 */
json evaluate(const ToolRequests& request, const std::vector<std::string>& expressions) {
  return request("inspector.evaluate", json{{"expressions", expressions}}).value("results", json::array());
}

McpToolResult evalTool(const ToolRequests& request, const McpParams& params) {
  const auto* list = params.optionalArray("expressions");
  if (list == nullptr || list->empty()) throw shared::SchemaError("要给 expressions（表达式数组）");
  std::vector<std::string> expressions;
  for (const auto& item : *list) {
    if (!item.is_string() || item.get<std::string>().empty()) throw shared::SchemaError("expressions 里每项必须是非空文字");
    expressions.push_back(item.get<std::string>());
  }
  std::string text;
  for (const auto& item : evaluate(request, expressions)) {
    if (!text.empty()) text += "\n";
    text += item.value("expression", "") + " = " + (item.contains("value") ? valueText(intField(item, "value")) : "错误：" + item.value("error", ""));
  }
  return formatToolResult(json{{"count", expressions.size()}, {"text", text}});
}

// ------------------------------------------------------------------ emu_watch

/** 一个监视项。 */
struct WatchItem {
  std::int64_t id{0};
  std::string name;
  std::string expression;
  /** 上一次 list 求得的值；没有求过或失败时为空。 */
  std::optional<std::int64_t> last;
};

struct WatchRegistry {
  std::mutex mutex;
  std::vector<WatchItem> items;
  std::int64_t nextId{1};
};

constexpr std::size_t MAX_WATCHES = 32;

McpToolResult watchTool(const ToolRequests& request, const McpParams& params, WatchRegistry& registry) {
  const auto action = params.enumOr("action", {"add", "list", "remove", "clear"}, "list");
  if (action == "add") {
    const auto expression = params.optionalString("expression");
    if (!expression || expression->empty()) throw shared::SchemaError("添加监视项要给 expression");
    // 先让核心检查写法，写错的不加。
    const auto checked = evaluate(request, {*expression});
    if (!checked.empty() && checked.front().contains("error")) throw shared::SchemaError("表达式写法不对：" + checked.front().value("error", ""));
    std::lock_guard lock(registry.mutex);
    if (registry.items.size() >= MAX_WATCHES) throw shared::SchemaError("监视项最多 32 个，先删掉不用的");
    WatchItem item;
    item.id = registry.nextId++;
    item.name = params.optionalString("name").value_or("");
    item.expression = *expression;
    registry.items.push_back(item);
    return formatToolResult(json{{"action", action}, {"id", item.id}, {"expression", item.expression}});
  }
  if (action == "remove") {
    const auto id = params.optionalInteger("id", 1);
    if (!id) throw shared::SchemaError("删除要给 id");
    std::lock_guard lock(registry.mutex);
    const auto found = std::find_if(registry.items.begin(), registry.items.end(), [&](const WatchItem& item) { return item.id == *id; });
    if (found == registry.items.end()) throw shared::SchemaError("没有编号为 " + std::to_string(*id) + " 的监视项");
    registry.items.erase(found);
    return formatToolResult(json{{"action", action}, {"id", *id}, {"removed", true}});
  }
  if (action == "clear") {
    std::lock_guard lock(registry.mutex);
    const auto removed = registry.items.size();
    registry.items.clear();
    return formatToolResult(json{{"action", action}, {"removed", removed}});
  }
  std::vector<WatchItem> items;
  {
    std::lock_guard lock(registry.mutex);
    items = registry.items;
  }
  if (items.empty()) return formatToolResult(json{{"action", action}, {"count", 0}, {"text", "还没有监视项，用 add 添加"}});
  std::vector<std::string> expressions;
  for (const auto& item : items) expressions.push_back(item.expression);
  const auto results = evaluate(request, expressions);
  std::string text;
  std::size_t changed = 0;
  std::lock_guard lock(registry.mutex);
  for (std::size_t index = 0; index < items.size() && index < results.size(); ++index) {
    const auto& result = results[index];
    std::string line = "#" + std::to_string(items[index].id) + "  " + (items[index].name.empty() ? items[index].expression : items[index].name + "（" + items[index].expression + "）") + " = ";
    std::optional<std::int64_t> value;
    if (result.contains("value")) {
      value = intField(result, "value");
      line += valueText(*value);
      if (items[index].last.has_value() && *items[index].last != *value) {
        line += "  变了（上次 " + std::to_string(*items[index].last) + "）";
        ++changed;
      }
    } else {
      line += "错误：" + result.value("error", "");
    }
    const auto found = std::find_if(registry.items.begin(), registry.items.end(), [&](const WatchItem& item) { return item.id == items[index].id; });
    if (found != registry.items.end()) found->last = value;
    if (!text.empty()) text += "\n";
    text += line;
  }
  return formatToolResult(json{{"action", action}, {"count", items.size()}, {"changed", changed}, {"text", text}});
}

}  // namespace

std::vector<McpTool> buildAnalysisTools(const Dispatcher& dispatch) {
  const auto registry = std::make_shared<WatchRegistry>();
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_ACCESS, dispatch, accessTool));
  tools.push_back(makeEmulatorTool(TOOL_EVAL, dispatch, evalTool));
  tools.push_back(makeEmulatorTool(TOOL_WATCH, dispatch, [registry](const ToolRequests& request, const McpParams& params) { return watchTool(request, params, *registry); }));
  return tools;
}

}  // namespace ember::infra::debug
