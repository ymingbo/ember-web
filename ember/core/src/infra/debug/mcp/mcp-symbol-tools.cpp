/*
 * ------------------------------------------------------------------------
 * 名称：mcp-symbol-tools.cpp
 * 说明：MCP 符号与地址映射类模拟器工具：emu_symbols（符号表：
 *       载入、查找、解析、带符号的反汇编）、emu_map（地址映射）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：符号文件由工具读取（不检查是否在工作区里，
 *       与 emu_load 一致，上限 32 MiB）并解析，再交给核心的符号表；
 *       反汇编里的符号替换在工具里做：从指令文字里取出操作数地址，一次交给核心解析。
 * ------------------------------------------------------------------------
 */

#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "infra/debug/mcp/mcp-symbol-files.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

constexpr std::uintmax_t MAX_SYMBOL_FILE_BYTES = 32ULL * 1024 * 1024;

std::int64_t intField(const json& object, const char* name) {
  const auto it = object.find(name);
  return it != object.end() && it->is_number() ? it->get<std::int64_t>() : 0;
}

/** 读符号文件的全部内容。 */
std::string readSymbolFile(const std::string& path) {
  namespace fs = std::filesystem;
  const fs::path file{std::u8string(path.begin(), path.end())};
  std::error_code error;
  if (!fs::is_regular_file(file, error)) throw shared::SchemaError("没有这个文件：" + path);
  const auto size = fs::file_size(file, error);
  if (error || size > MAX_SYMBOL_FILE_BYTES) throw shared::SchemaError("符号文件太大（上限 32 MiB）：" + path);
  std::ifstream stream(file, std::ios::binary);
  std::string content(static_cast<std::size_t>(size), '\0');
  stream.read(content.data(), static_cast<std::streamsize>(size));
  if (!stream) throw shared::SchemaError("无法读取文件：" + path);
  return content;
}

/** 符号写成“name”或“name+偏移”。 */
std::string symbolText(const std::string& name, std::int64_t offset) { return offset == 0 ? name : name + "+" + std::to_string(offset); }

// ------------------------------------------------------------------ emu_symbols

McpToolResult loadAction(const ToolRequests& request, const McpParams& params) {
  const auto file = params.optionalString("file");
  if (!file || file->empty()) throw shared::SchemaError("载入符号要给 file（符号文件的绝对路径）");
  const auto parsed = parseSymbolFile(readSymbolFile(*file), params.enumOr("format", {"auto", "dbg", "vice", "text"}, "auto"));
  json symbols = json::array();
  for (const auto& symbol : parsed.symbols) symbols.push_back(json{{"name", symbol.name.substr(0, 128)}, {"address", symbol.address}});
  const auto result = request("inspector.symbolsLoad", json{{"symbols", symbols}, {"replace", params.optionalBoolean("replace", true)}});
  return formatToolResult(json{{"action", "load"}, {"format", parsed.format}, {"parsed", parsed.symbols.size()}, {"skippedLines", parsed.skipped}, {"total", result.value("total", 0)}});
}

McpToolResult findAction(const ToolRequests& request, const McpParams& params) {
  json body = json::object();
  if (const auto query = params.optionalString("query")) body["query"] = *query;
  if (const auto limit = params.optionalInteger("limit", 1, 1000)) body["limit"] = *limit;
  const auto result = request("inspector.symbolsFind", body);
  std::string text;
  if (const auto it = result.find("symbols"); it != result.end() && it->is_array()) {
    for (const auto& symbol : *it) {
      if (!text.empty()) text += "\n";
      text += dollarHex(static_cast<std::uint64_t>(intField(symbol, "address")), 4) + "  " + symbol.value("name", "");
    }
  }
  return formatToolResult(json{{"action", "find"}, {"total", result.value("total", 0)}, {"text", text}});
}

McpToolResult resolveAction(const ToolRequests& request, const McpParams& params) {
  const auto address = params.optionalAddress("address");
  if (!address) throw shared::SchemaError("解析要给 address");
  const auto maxOffset = params.optionalInteger("maxOffset", 0, 65535).value_or(255);
  const auto result = request("inspector.symbolsResolve", json{{"addresses", json::array({*address})}, {"maxOffset", maxOffset}});
  std::string text = "没有符号";
  if (const auto it = result.find("symbols"); it != result.end() && it->is_array() && !it->empty()) text = symbolText(it->front().value("name", ""), intField(it->front(), "offset"));
  return formatToolResult(json{{"action", "resolve"}, {"address", dollarHex(*address, 4)}, {"text", text}});
}

/**
 * 指令文字里的操作数地址：取 $ 后的 2 或 4 位十六进制，立即数（#$xx）
 * 与“= 值”之后的不算；没有时返回 -1，并给出它在文字里的起止。
 */
struct OperandSpan {
  std::int64_t address{-1};
  std::size_t begin{0};
  std::size_t end{0};
};

OperandSpan findOperand(const std::string& text) {
  const std::size_t space = text.find(' ');
  if (space == std::string::npos) return {};
  std::size_t limit = text.find(" = ", space);
  if (limit == std::string::npos) limit = text.find(" @ ", space);
  if (limit == std::string::npos) limit = text.size();
  for (std::size_t at = space; at < limit; ++at) {
    if (text[at] != '$' || (at > 0 && text[at - 1] == '#')) continue;
    std::size_t digits = 0;
    while (at + 1 + digits < limit && std::isxdigit(static_cast<unsigned char>(text[at + 1 + digits])) != 0) ++digits;
    if (digits != 2 && digits != 4) continue;
    return {std::stoll(text.substr(at + 1, digits), nullptr, 16), at, at + 1 + digits};
  }
  return {};
}

McpToolResult disasmAction(const ToolRequests& request, const McpParams& params) {
  const auto address = params.optionalAddress("address");
  if (!address) throw shared::SchemaError("反汇编要给 address");
  const auto count = params.optionalInteger("count", 1, 256).value_or(16);
  const auto result = request("inspector.disassemble", json{{"address", *address}, {"count", count}});
  const json empty = json::array();
  const json& instructions = result.contains("instructions") && result["instructions"].is_array() ? result["instructions"] : empty;
  std::set<std::int64_t> wanted;
  for (const auto& instruction : instructions) {
    wanted.insert(intField(instruction, "address"));
    if (const auto operand = findOperand(instruction.value("text", "")); operand.address >= 0) wanted.insert(operand.address);
  }
  std::map<std::int64_t, std::string> names;
  if (!wanted.empty()) {
    const auto resolved = request("inspector.symbolsResolve", json{{"addresses", json(std::vector<std::int64_t>(wanted.begin(), wanted.end()))}, {"maxOffset", 0}});
    if (const auto it = resolved.find("symbols"); it != resolved.end() && it->is_array()) {
      for (const auto& symbol : *it) names[intField(symbol, "address")] = symbol.value("name", "");
    }
  }
  std::string listing;
  for (const auto& instruction : instructions) {
    const auto here = intField(instruction, "address");
    if (!listing.empty()) listing += "\n";
    if (const auto label = names.find(here); label != names.end()) listing += label->second + ":\n";
    std::string text = instruction.value("text", "");
    if (const auto operand = findOperand(text); operand.address >= 0) {
      if (const auto symbol = names.find(operand.address); symbol != names.end()) text = text.substr(0, operand.begin) + symbol->second + text.substr(operand.end);
    }
    listing += "  " + dollarHex(static_cast<std::uint64_t>(here), 4) + "  " + instruction.value("bytes", "") + std::string(instruction.value("bytes", "").size() < 8 ? 8 - instruction.value("bytes", "").size() : 0, ' ') + "  " + text;
  }
  return formatToolResult(json{{"action", "disasm"}, {"listing", listing}});
}

McpToolResult symbolsTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"load", "find", "resolve", "disasm", "clear"}, "find");
  if (action == "load") return loadAction(request, params);
  if (action == "find") return findAction(request, params);
  if (action == "resolve") return resolveAction(request, params);
  if (action == "disasm") return disasmAction(request, params);
  return formatToolResult(json{{"action", action}, {"removed", request("inspector.symbolsClear").value("removed", 0)}});
}

// ------------------------------------------------------------------ emu_map

McpToolResult mapTool(const ToolRequests& request, const McpParams& params) {
  const auto space = params.enumOr("space", {"cpu", "ppu"}, "cpu");
  json body{{"space", space}};
  if (const auto address = params.optionalAddress("address")) body["address"] = *address;
  if (const auto length = params.optionalInteger("length", 1, 65536)) body["length"] = *length;
  if (const auto granularity = params.optionalInteger("granularity", 1, 4096)) body["granularity"] = *granularity;
  const auto result = request("inspector.memoryMap", body);
  std::string text;
  if (const auto it = result.find("ranges"); it != result.end() && it->is_array()) {
    for (const auto& range : *it) {
      if (!text.empty()) text += "\n";
      const auto first = static_cast<std::uint64_t>(intField(range, "first"));
      const auto last = static_cast<std::uint64_t>(intField(range, "last"));
      text += dollarHex(first, 4) + "-" + dollarHex(last, 4) + "  " + range.value("kind", "");
      if (const auto region = range.value("region", ""); !region.empty()) text += "  " + region + " + " + dollarHex(static_cast<std::uint64_t>(intField(range, "offset")), 4);
      text += "  " + range.value("description", "");
    }
  }
  return formatToolResult(json{{"space", space}, {"text", text}});
}

}  // namespace

std::vector<McpTool> buildSymbolTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_SYMBOLS, dispatch, symbolsTool));
  tools.push_back(makeEmulatorTool(TOOL_MAP, dispatch, mapTool));
  return tools;
}

}  // namespace ember::infra::debug
