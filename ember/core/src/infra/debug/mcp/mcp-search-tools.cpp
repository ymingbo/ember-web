/*
 * ------------------------------------------------------------------------
 * 名称：mcp-search-tools.cpp
 * 说明：MCP 内存研究类模拟器工具：emu_search（内存搜索）、emu_cheat（金手指）、
 *       emu_memory（字节序列查找、转储、载入、填充、快照与比较）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：搜索的快照与候选保存在核心里，金手指表由 cheats 模块保存（和界面里的是同一张表），
 *       工具只组合 inspector.search*、cheats.*、findMemory、dumpMemory、loadMemory 与
 *       readMemory、writeMemory；
 *       emu_memory 的 snapshot 与 diff 只在工具里保存一小段内存，用来比较。
 * ------------------------------------------------------------------------
 */

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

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

/** 地址写成 $ 开头的十六进制；超过 16 位的空间用 6 位。 */
std::string addressText(std::uint64_t address) { return dollarHex(address, address > 0xFFFF ? 6 : 4); }

/** 必填的整数编号。 */
std::int64_t requireId(const McpParams& params, const char* what) {
  const auto id = params.optionalInteger("id", 1);
  if (!id) throw shared::SchemaError(std::string(what) + "要给 id");
  return *id;
}

// ------------------------------------------------------------------ emu_search

json searchSummary(const json& search) {
  json output = json::object();
  for (const char* name : {"id", "space", "address", "length", "width", "isSigned", "bigEndian", "count"}) {
    if (const auto it = search.find(name); it != search.end()) output[name] = *it;
  }
  return output;
}

McpToolResult searchTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.optionalEnum("action", {"start", "filter", "list", "close"});
  if (!action) throw shared::SchemaError("要给 action（start、filter、list、close）");
  constexpr std::int64_t VALUE_MIN = -2'147'483'648LL;
  constexpr std::int64_t VALUE_MAX = 4'294'967'295LL;
  if (*action == "start") {
    json body{{"space", params.optionalString("space").value_or("cpu")}};
    if (const auto address = params.optionalAddress("address", 0xFFFFFFFF)) body["address"] = *address;
    if (const auto length = params.optionalInteger("length", 1, 4'194'304)) body["length"] = *length;
    if (const auto width = params.optionalInteger("width", 1, 4)) body["width"] = *width;
    if (params.find("signed") != nullptr) body["isSigned"] = params.optionalBoolean("signed", false);
    if (params.find("bigEndian") != nullptr) body["bigEndian"] = params.optionalBoolean("bigEndian", false);
    if (const auto compare = params.optionalEnum("compare", {"any", "equal", "notEqual", "greater", "greaterEqual", "less", "lessEqual", "changed", "unchanged", "increased", "decreased"})) body["compare"] = *compare;
    if (const auto value = params.optionalInteger("value", VALUE_MIN, VALUE_MAX)) body["value"] = *value;
    const auto result = request("inspector.searchStart", body);
    return formatToolResult(json{{"action", *action}, {"search", searchSummary(result.value("search", json::object()))}});
  }
  const auto id = requireId(params, "这个操作");
  if (*action == "filter") {
    const auto compare = params.optionalEnum("compare", {"any", "equal", "notEqual", "greater", "greaterEqual", "less", "lessEqual", "changed", "unchanged", "increased", "decreased"});
    if (!compare) throw shared::SchemaError("筛选要给 compare");
    json body{{"id", id}, {"compare", *compare}};
    if (const auto value = params.optionalInteger("value", VALUE_MIN, VALUE_MAX)) body["value"] = *value;
    const auto result = request("inspector.searchFilter", body);
    return formatToolResult(json{{"action", *action}, {"search", searchSummary(result.value("search", json::object()))}});
  }
  if (*action == "list") {
    json body{{"id", id}};
    if (const auto offset = params.optionalInteger("offset", 0)) body["offset"] = *offset;
    if (const auto limit = params.optionalInteger("limit", 1, 1000)) body["limit"] = *limit;
    const auto result = request("inspector.searchList", body);
    std::string text;
    if (const auto it = result.find("matches"); it != result.end() && it->is_array()) {
      for (const auto& match : *it) {
        if (!text.empty()) text += "\n";
        text += addressText(static_cast<std::uint64_t>(intField(match, "address"))) + "  值 " + std::to_string(intField(match, "value")) + "  上次 " + std::to_string(intField(match, "previous"));
      }
    }
    return formatToolResult(json{{"action", *action}, {"search", searchSummary(result.value("search", json::object()))}, {"text", text}});
  }
  request("inspector.searchClose", json{{"id", id}});
  return formatToolResult(json{{"action", *action}, {"id", id}, {"closed", true}});
}

// ------------------------------------------------------------------ emu_cheat

/** 把一项金手指写成一行。 */
std::string cheatLine(const json& cheat) {
  const auto digits = static_cast<int>(std::max<std::int64_t>(intField(cheat, "width"), 1) * 2);
  std::string line = "#" + std::to_string(intField(cheat, "id")) + "  " + textField(cheat, "kind") + "  " + addressText(static_cast<std::uint64_t>(intField(cheat, "address"))) + " = " + dollarHex(static_cast<std::uint64_t>(intField(cheat, "value")), digits);
  if (cheat.contains("compare")) line += "（原值是 " + dollarHex(static_cast<std::uint64_t>(intField(cheat, "compare")), 2) + " 才替换）";
  line += cheat.value("enabled", true) ? "  已启用" : "  已停用";
  if (const auto name = textField(cheat, "name"); !name.empty()) line += "  " + name;
  if (const auto code = textField(cheat, "code"); !code.empty()) line += "  码 " + code;
  return line;
}

json cheatDisplay(const json& cheat) {
  json output = cheat;
  const auto digits = static_cast<int>(std::max<std::int64_t>(intField(cheat, "width"), 1) * 2);
  output["address"] = addressText(static_cast<std::uint64_t>(intField(cheat, "address")));
  output["value"] = dollarHex(static_cast<std::uint64_t>(intField(cheat, "value")), digits);
  if (cheat.contains("compare")) output["compare"] = dollarHex(static_cast<std::uint64_t>(intField(cheat, "compare")), 2);
  return output;
}

McpToolResult cheatTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"add", "list", "enable", "disable", "remove", "clear", "decode"}, "list");
  if (action == "add") {
    const auto code = params.optionalString("code");
    json body = json::object();
    if (const auto name = params.optionalString("name")) body["name"] = *name;
    if (code) {
      body["code"] = *code;
    } else {
      const auto address = params.optionalAddress("address");
      const auto value = params.optionalInteger("value", 0, 4'294'967'295LL);
      if (!address || !value) throw shared::SchemaError("添加金手指要给 address 与 value（也可以只给 code）");
      body["kind"] = params.optionalEnum("kind", {"freeze", "patch"}).value_or("freeze");
      body["address"] = *address;
      body["value"] = *value;
      if (const auto width = params.optionalInteger("width", 1, 4)) body["width"] = *width;
      if (const auto compare = params.optionalInteger("compare", 0, 255)) body["compare"] = *compare;
    }
    const auto cheat = request("cheats.add", body).value("cheat", json::object());
    return formatToolResult(json{{"action", action}, {"cheat", cheatDisplay(cheat)}, {"text", cheatLine(cheat)}});
  }
  if (action == "list") {
    const auto result = request("cheats.list");
    json cheats = json::array();
    std::string text;
    if (const auto it = result.find("cheats"); it != result.end() && it->is_array()) {
      for (const auto& cheat : *it) {
        cheats.push_back(cheatDisplay(cheat));
        if (!text.empty()) text += "\n";
        text += cheatLine(cheat);
      }
    }
    return formatToolResult(json{{"action", action}, {"count", cheats.size()}, {"masterEnabled", result.value("enabled", true)}, {"text", text}});
  }
  if (action == "enable" || action == "disable") {
    const auto cheat = request("cheats.update", json{{"id", requireId(params, "启用与停用")}, {"enabled", action == "enable"}}).value("cheat", json::object());
    return formatToolResult(json{{"action", action}, {"text", cheatLine(cheat)}});
  }
  if (action == "remove") {
    const auto id = requireId(params, "删除");
    request("cheats.remove", json{{"id", id}});
    return formatToolResult(json{{"action", action}, {"id", id}, {"removed", true}});
  }
  if (action == "clear") {
    return formatToolResult(json{{"action", action}, {"removed", request("cheats.clear").value("removed", 0)}});
  }
  const auto code = params.optionalString("code");
  if (!code || code->empty()) throw shared::SchemaError("解码要给 code（金手指码）");
  const auto decoded = request("cheats.decode", json{{"code", *code}});
  const auto digits = static_cast<int>(std::max<std::int64_t>(intField(decoded, "width"), 1) * 2);
  json output{{"action", action}, {"code", *code}, {"kind", textField(decoded, "kind")}, {"address", addressText(static_cast<std::uint64_t>(intField(decoded, "address")))}, {"value", dollarHex(static_cast<std::uint64_t>(intField(decoded, "value")), digits)}, {"width", intField(decoded, "width")}};
  if (decoded.contains("compare")) output["compare"] = dollarHex(static_cast<std::uint64_t>(intField(decoded, "compare")), 2);
  return formatToolResult(output);
}

// ------------------------------------------------------------------ emu_memory

/** 工具里保存的内存快照。 */
struct MemorySnapshot {
  std::string space;
  std::uint32_t address{0};
  std::vector<std::uint8_t> bytes;
};

struct SnapshotRegistry {
  std::mutex mutex;
  std::map<std::string, MemorySnapshot> snapshots;
};

constexpr std::int64_t MAX_SNAPSHOT_BYTES = 1'048'576;
constexpr std::size_t MAX_SNAPSHOTS = 8;
constexpr std::int64_t WRITE_CHUNK = 65536;

/** 解析 find 的十六进制字节序列：?? 表示任意字节。 */
void parseHexPattern(const std::string& text, std::vector<std::int64_t>& pattern, std::vector<std::int64_t>& mask) {
  std::size_t index = 0;
  while (index < text.size()) {
    while (index < text.size() && (text[index] == ' ' || text[index] == ',' || text[index] == '\t')) ++index;
    if (index >= text.size()) break;
    std::size_t end = index;
    while (end < text.size() && text[end] != ' ' && text[end] != ',' && text[end] != '\t') ++end;
    const std::string token = text.substr(index, end - index);
    index = end;
    if (token == "??" || token == "?") {
      pattern.push_back(0);
      mask.push_back(0);
      continue;
    }
    if (token.empty() || token.size() > 2) throw shared::SchemaError("hex 里的每个字节写成 1 到 2 位十六进制，如 A9，或 ?? 表示任意：" + token);
    std::int64_t value = 0;
    for (const char c : token) {
      if (!std::isxdigit(static_cast<unsigned char>(c))) throw shared::SchemaError("hex 里有不是十六进制的字符：" + token);
      value = value * 16 + (std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::tolower(static_cast<unsigned char>(c)) - 'a' + 10);
    }
    pattern.push_back(value);
    mask.push_back(255);
  }
}

McpToolResult findAction(const ToolRequests& request, const McpParams& params, const std::string& space) {
  const auto hex = params.optionalString("hex");
  const auto text = params.optionalString("text");
  if ((hex.has_value() && !hex->empty()) == (text.has_value() && !text->empty())) throw shared::SchemaError("find 要给 hex 或 text，二选一");
  std::vector<std::int64_t> pattern;
  std::vector<std::int64_t> mask;
  if (hex && !hex->empty()) {
    parseHexPattern(*hex, pattern, mask);
  } else {
    for (const char c : *text) {
      pattern.push_back(static_cast<unsigned char>(c));
      mask.push_back(255);
    }
  }
  if (pattern.empty()) throw shared::SchemaError("要找的字节序列是空的");
  json body{{"space", space}, {"pattern", pattern}};
  bool wildcard = false;
  for (const auto bits : mask) wildcard = wildcard || bits != 255;
  if (wildcard) body["mask"] = mask;
  if (const auto address = params.optionalAddress("address", 0xFFFFFFFF)) body["address"] = *address;
  if (const auto length = params.optionalInteger("length", 1, 16'777'216)) body["length"] = *length;
  if (const auto limit = params.optionalInteger("limit", 1, 1000)) body["limit"] = *limit;
  const auto result = request("inspector.findMemory", body);
  std::string lines;
  std::size_t shown = 0;
  if (const auto it = result.find("addresses"); it != result.end() && it->is_array()) {
    for (const auto& address : *it) {
      if (!lines.empty()) lines += (shown % 8 == 0) ? "\n" : "  ";
      lines += addressText(address.get<std::uint64_t>());
      ++shown;
    }
  }
  return formatToolResult(json{{"action", "find"}, {"space", space}, {"total", result.value("total", 0)}, {"shown", shown}, {"text", lines}});
}

/** 读一段内存；一次最多 1 MiB。 */
std::vector<std::uint8_t> readRange(const ToolRequests& request, const std::string& space, std::uint32_t address, std::int64_t length) {
  const auto bytes = binaryData(request("inspector.readMemory", json{{"space", space}, {"address", address}, {"length", length}}));
  if (static_cast<std::int64_t>(bytes.size()) != length) throw shared::SchemaError("读到的字节数与要求的不一致");
  return bytes;
}

McpToolResult fillAction(const ToolRequests& request, const McpParams& params, const std::string& space) {
  const auto address = params.optionalAddress("address", 0xFFFFFFFF);
  const auto length = params.optionalInteger("length", 1, MAX_SNAPSHOT_BYTES);
  const auto value = params.optionalInteger("value", 0, 255);
  if (!address || !length || !value) throw shared::SchemaError("fill 要给 address、length（最多 1048576）与 value");
  for (std::int64_t done = 0; done < *length; done += WRITE_CHUNK) {
    const auto count = std::min(WRITE_CHUNK, *length - done);
    request("inspector.writeMemory", json{{"space", space}, {"address", *address + done}, {"bytes", std::vector<std::int64_t>(static_cast<std::size_t>(count), *value)}});
  }
  return formatToolResult(json{{"action", "fill"}, {"space", space}, {"address", addressText(*address)}, {"length", *length}, {"value", dollarHex(static_cast<std::uint64_t>(*value), 2)}});
}

McpToolResult snapshotAction(const ToolRequests& request, const McpParams& params, const std::string& space, SnapshotRegistry& registry) {
  const auto name = params.optionalString("name");
  const auto length = params.optionalInteger("length", 1, MAX_SNAPSHOT_BYTES);
  if (!name || name->empty() || !length) throw shared::SchemaError("snapshot 要给 name 与 length（最多 1048576）");
  const std::uint32_t address = params.optionalAddress("address", 0xFFFFFFFF).value_or(0);
  MemorySnapshot snapshot{space, address, readRange(request, space, address, *length)};
  std::lock_guard lock(registry.mutex);
  if (!registry.snapshots.contains(*name) && registry.snapshots.size() >= MAX_SNAPSHOTS) throw shared::SchemaError("快照最多 8 个，先用同名覆盖或换一个名字覆盖");
  registry.snapshots[*name] = std::move(snapshot);
  return formatToolResult(json{{"action", "snapshot"}, {"name", *name}, {"space", space}, {"address", addressText(address)}, {"length", *length}});
}

McpToolResult diffAction(const ToolRequests& request, const McpParams& params, SnapshotRegistry& registry) {
  const auto name = params.optionalString("name");
  if (!name || name->empty()) throw shared::SchemaError("diff 要给 name（snapshot 的快照名）");
  MemorySnapshot before;
  {
    std::lock_guard lock(registry.mutex);
    const auto found = registry.snapshots.find(*name);
    if (found == registry.snapshots.end()) throw shared::SchemaError("没有名为 " + *name + " 的快照，先用 snapshot 记一个");
    before = found->second;
  }
  const auto now = readRange(request, before.space, before.address, static_cast<std::int64_t>(before.bytes.size()));
  const auto limit = static_cast<std::size_t>(params.optionalInteger("limit", 1, 1000).value_or(100));
  std::string lines;
  std::size_t changed = 0;
  for (std::size_t index = 0; index < now.size(); ++index) {
    if (now[index] == before.bytes[index]) continue;
    if (changed++ < limit) {
      if (!lines.empty()) lines += "\n";
      lines += addressText(before.address + index) + "  " + dollarHex(before.bytes[index], 2) + " -> " + dollarHex(now[index], 2);
    }
  }
  if (params.optionalBoolean("update", false)) {
    std::lock_guard lock(registry.mutex);
    registry.snapshots[*name].bytes = now;
  }
  return formatToolResult(json{{"action", "diff"}, {"name", *name}, {"changed", changed}, {"shown", std::min(changed, limit)}, {"text", lines}});
}

McpToolResult memoryTool(const ToolRequests& request, const McpParams& params, SnapshotRegistry& registry) {
  const auto action = params.optionalEnum("action", {"find", "dump", "load", "fill", "snapshot", "diff"});
  if (!action) throw shared::SchemaError("要给 action（find、dump、load、fill、snapshot、diff）");
  const auto space = params.optionalString("space").value_or("cpu");
  if (*action == "find") return findAction(request, params, space);
  if (*action == "fill") return fillAction(request, params, space);
  if (*action == "snapshot") return snapshotAction(request, params, space, registry);
  if (*action == "diff") return diffAction(request, params, registry);
  const auto file = params.optionalString("file");
  if (!file || file->empty()) throw shared::SchemaError("这个操作要给 file（文件名，不含目录）");
  if (*action == "dump") {
    json body{{"space", space}, {"file", *file}};
    if (const auto address = params.optionalAddress("address", 0xFFFFFFFF)) body["address"] = *address;
    if (const auto length = params.optionalInteger("length", 1, 16'777'216)) body["length"] = *length;
    const auto result = request("inspector.dumpMemory", body);
    return formatToolResult(json{{"action", *action}, {"file", result.value("file", "")}, {"size", result.value("size", 0)}});
  }
  json body{{"space", space}, {"file", *file}};
  if (const auto address = params.optionalAddress("address", 0xFFFFFFFF)) body["address"] = *address;
  return formatToolResult(json{{"action", *action}, {"written", request("inspector.loadMemory", body).value("written", 0)}});
}

}  // namespace

std::vector<McpTool> buildSearchTools(const Dispatcher& dispatch) {
  const auto registry = std::make_shared<SnapshotRegistry>();
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_SEARCH, dispatch, searchTool));
  tools.push_back(makeEmulatorTool(TOOL_CHEAT, dispatch, cheatTool));
  tools.push_back(makeEmulatorTool(TOOL_MEMORY, dispatch, [registry](const ToolRequests& request, const McpParams& params) { return memoryTool(request, params, *registry); }));
  return tools;
}

}  // namespace ember::infra::debug
