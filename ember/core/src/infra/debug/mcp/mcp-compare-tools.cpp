/*
 * ------------------------------------------------------------------------
 * 名称：mcp-compare-tools.cpp
 * 说明：MCP 比较工具：emu_compare（记下画面或机器状态，之后与现在的比较，列出差别）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：记下的画面与状态只保存在工具里（内存），最多各 8 份；画面用未压缩的 RGBA 比较，状态用
 *       inspector.getState 的各状态项比较。
 * ------------------------------------------------------------------------
 */

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 最多保存的画面与状态份数。 */
constexpr std::size_t MAX_ENTRIES = 8;
/** 差异图的行列数。 */
constexpr std::uint32_t GRID = 8;
/** 状态差别最多列几项。 */
constexpr std::size_t MAX_STATE_LINES = 200;

/** 记下的一幅画面。 */
struct Shot {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::vector<std::uint8_t> rgba;
};

/** 记下的状态：“模块.状态项” → 值。 */
using StateMap = std::map<std::string, std::int64_t>;

struct CompareRegistry {
  std::mutex mutex;
  std::map<std::string, Shot> shots;
  std::map<std::string, StateMap> states;
};

/** 取现在的画面（未压缩的 RGBA）。 */
Shot captureShot(const ToolRequests& request) {
  const auto result = request("output.screenshot", json{{"format", "rgba"}});
  Shot shot;
  shot.width = result.value("width", 0U);
  shot.height = result.value("height", 0U);
  shot.rgba = binaryData(result);
  if (shot.width == 0 || shot.height == 0 || shot.rgba.size() != static_cast<std::size_t>(shot.width) * shot.height * 4) throw shared::SchemaError("取不到画面（机器要通电并运行过）");
  return shot;
}

/** 取现在的状态。 */
StateMap captureState(const ToolRequests& request) {
  StateMap state;
  const auto result = request("inspector.getState");
  if (const auto it = result.find("states"); it != result.end() && it->is_array()) {
    for (const json& module : *it) {
      const auto name = module.value("module", std::string());
      if (const auto fields = module.find("fields"); fields != module.end() && fields->is_array()) {
        for (const json& field : *fields) state[name + "." + field.value("name", std::string())] = field.value("value", std::int64_t{0});
      }
    }
  }
  return state;
}

std::string requireName(const McpParams& params, const char* key) {
  const std::string name = params.requireString(key);
  if (name.size() > 32) throw shared::SchemaError(std::string(key) + " 最长 32 个字符");
  return name;
}

McpToolResult screenAction(const ToolRequests& request, const McpParams& params, CompareRegistry& registry) {
  const std::string name = requireName(params, "name");
  const auto threshold = static_cast<int>(params.optionalInteger("threshold", 0, 255).value_or(0));
  Shot before;
  {
    std::lock_guard lock(registry.mutex);
    const auto found = registry.shots.find(name);
    if (found == registry.shots.end()) throw shared::SchemaError("没有名为 " + name + " 的画面，先用 shot 记一个");
    before = found->second;
  }
  const Shot now = captureShot(request);
  if (now.width != before.width || now.height != before.height) {
    return formatToolResult(json{{"action", "screen"}, {"name", name}, {"sameSize", false}, {"text", "画面大小变了：记下的是 " + std::to_string(before.width) + "×" + std::to_string(before.height) + "，现在是 " + std::to_string(now.width) + "×" + std::to_string(now.height)}});
  }
  std::uint64_t changed = 0;
  std::uint32_t minX = now.width;
  std::uint32_t minY = now.height;
  std::uint32_t maxX = 0;
  std::uint32_t maxY = 0;
  std::vector<std::uint64_t> cells(GRID * GRID, 0);
  for (std::uint32_t y = 0; y < now.height; ++y) {
    for (std::uint32_t x = 0; x < now.width; ++x) {
      const std::size_t index = (static_cast<std::size_t>(y) * now.width + x) * 4;
      bool different = false;
      for (std::size_t channel = 0; channel < 3 && !different; ++channel) different = std::abs(static_cast<int>(now.rgba[index + channel]) - static_cast<int>(before.rgba[index + channel])) > threshold;
      if (!different) continue;
      ++changed;
      minX = std::min(minX, x);
      minY = std::min(minY, y);
      maxX = std::max(maxX, x);
      maxY = std::max(maxY, y);
      ++cells[(y * GRID / now.height) * GRID + (x * GRID / now.width)];
    }
  }
  const std::uint64_t total = static_cast<std::uint64_t>(now.width) * now.height;
  std::string grid;
  for (std::uint32_t row = 0; row < GRID; ++row) {
    for (std::uint32_t column = 0; column < GRID; ++column) {
      const std::uint64_t cellTotal = static_cast<std::uint64_t>(now.width / GRID) * (now.height / GRID);
      const std::uint64_t percent = cellTotal == 0 ? 0 : cells[row * GRID + column] * 100 / cellTotal;
      char buffer[8];
      std::snprintf(buffer, sizeof(buffer), "%4llu", static_cast<unsigned long long>(percent));
      grid += buffer;
    }
    grid += "\n";
  }
  json result{{"action", "screen"}, {"name", name}, {"sameSize", true}, {"changedPixels", changed}, {"totalPixels", total}, {"percent", static_cast<double>(changed) * 100.0 / static_cast<double>(total)}};
  if (changed > 0) result["box"] = json{{"x", minX}, {"y", minY}, {"width", maxX - minX + 1}, {"height", maxY - minY + 1}};
  result["text"] = changed == 0 ? "画面完全相同" : "按 8×8 格子统计，每格是这一格里不同像素的百分比（行从上到下，列从左到右）：\n" + grid;
  return formatToolResult(result);
}

McpToolResult stateDiffAction(const ToolRequests& request, const McpParams& params, CompareRegistry& registry) {
  const std::string name = requireName(params, "name");
  const auto other = params.optionalString("other");
  StateMap left;
  StateMap right;
  {
    std::lock_guard lock(registry.mutex);
    const auto found = registry.states.find(name);
    if (found == registry.states.end()) throw shared::SchemaError("没有名为 " + name + " 的状态，先用 state 记一个");
    left = found->second;
    if (other.has_value() && !other->empty()) {
      const auto second = registry.states.find(*other);
      if (second == registry.states.end()) throw shared::SchemaError("没有名为 " + *other + " 的状态");
      right = second->second;
    }
  }
  if (!other.has_value() || other->empty()) right = captureState(request);
  std::size_t changed = 0;
  std::string lines;
  for (const auto& [key, value] : left) {
    const auto found = right.find(key);
    if (found != right.end() && found->second == value) continue;
    if (++changed > MAX_STATE_LINES) continue;
    if (!lines.empty()) lines += "\n";
    lines += key + "  " + std::to_string(value) + "（" + dollarHex(static_cast<std::uint64_t>(value), 4) + "） -> " + (found == right.end() ? std::string("（没有）") : std::to_string(found->second) + "（" + dollarHex(static_cast<std::uint64_t>(found->second), 4) + "）");
  }
  for (const auto& [key, value] : right) {
    if (left.contains(key)) continue;
    if (++changed > MAX_STATE_LINES) continue;
    if (!lines.empty()) lines += "\n";
    lines += key + "  （没有） -> " + std::to_string(value);
  }
  return formatToolResult(json{{"action", "stateDiff"}, {"name", name}, {"changed", changed}, {"text", changed == 0 ? std::string("状态完全相同") : lines}});
}

McpToolResult compareTool(const ToolRequests& request, const McpParams& params, CompareRegistry& registry) {
  const auto action = params.optionalEnum("action", {"shot", "screen", "state", "stateDiff", "list", "clear"});
  if (!action) throw shared::SchemaError("要给 action（shot、screen、state、stateDiff、list、clear）");
  if (*action == "shot") {
    const std::string name = requireName(params, "name");
    Shot shot = captureShot(request);
    std::lock_guard lock(registry.mutex);
    if (!registry.shots.contains(name) && registry.shots.size() >= MAX_ENTRIES) throw shared::SchemaError("画面最多记 8 个，先用同名覆盖或 clear");
    registry.shots[name] = std::move(shot);
    return formatToolResult(json{{"action", "shot"}, {"name", name}, {"width", registry.shots[name].width}, {"height", registry.shots[name].height}});
  }
  if (*action == "screen") return screenAction(request, params, registry);
  if (*action == "state") {
    const std::string name = requireName(params, "name");
    StateMap state = captureState(request);
    std::lock_guard lock(registry.mutex);
    if (!registry.states.contains(name) && registry.states.size() >= MAX_ENTRIES) throw shared::SchemaError("状态最多记 8 个，先用同名覆盖或 clear");
    const auto count = state.size();
    registry.states[name] = std::move(state);
    return formatToolResult(json{{"action", "state"}, {"name", name}, {"fields", count}});
  }
  if (*action == "stateDiff") return stateDiffAction(request, params, registry);
  std::lock_guard lock(registry.mutex);
  if (*action == "clear") {
    registry.shots.clear();
    registry.states.clear();
    return formatToolResult(json{{"action", "clear"}, {"cleared", true}});
  }
  json shots = json::array();
  for (const auto& [name, shot] : registry.shots) shots.push_back(json{{"name", name}, {"width", shot.width}, {"height", shot.height}});
  json states = json::array();
  for (const auto& [name, state] : registry.states) states.push_back(json{{"name", name}, {"fields", state.size()}});
  return formatToolResult(json{{"action", "list"}, {"shots", shots}, {"states", states}});
}

}  // namespace

std::vector<McpTool> buildCompareTools(const Dispatcher& dispatch) {
  const auto registry = std::make_shared<CompareRegistry>();
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_COMPARE, dispatch, [registry](const ToolRequests& request, const McpParams& params) { return compareTool(request, params, *registry); }));
  return tools;
}

}  // namespace ember::infra::debug
