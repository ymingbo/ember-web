/*
 * ------------------------------------------------------------------------
 * 名称：mcp-emulator-tools.cpp
 * 说明：MCP 模拟器工具共用的请求调用与结果整理，见 mcp-emulator-tools.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-emulator-tools.hpp"

#include <cctype>
#include <iterator>
#include <utility>

#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

namespace {

/** 单次结果的最大字符数（按 UTF-8 字符算）。 */
constexpr std::size_t MAX_RESULT_CHARS = 20000;

/** 原样输出的多行文字字段。 */
constexpr const char* TEXT_FIELDS[] = {"text", "listing"};

std::string dumpJson(const nlohmann::json& json) { return json.dump(2, ' ', false, nlohmann::json::error_handler_t::replace); }

/** 截断过长的文字：保留开头的 MAX_RESULT_CHARS 个字符，不拆开多字节字符。 */
std::string truncate(const std::string& text) {
  std::size_t chars = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;
    if (chars++ == MAX_RESULT_CHARS) {
      std::size_t total = chars - 1;
      for (std::size_t j = i; j < text.size(); ++j) {
        if ((static_cast<unsigned char>(text[j]) & 0xC0) != 0x80) ++total;
      }
      return text.substr(0, i) + "\n\n…（输出共 " + std::to_string(total) + " 个字符，已截断；请缩小地址范围，或分次读取）";
    }
  }
  return text;
}

}  // namespace

McpTool makeEmulatorTool(const McpToolDefinition& definition, const Dispatcher& dispatch, ToolHandler handler) {
  McpTool tool;
  tool.name = std::string(definition.name);
  tool.description = std::string(definition.description);
  tool.inputSchema = nlohmann::json::parse(definition.inputSchema);
  tool.call = [dispatch, handler = std::move(handler)](const nlohmann::json& arguments, const platform::CancellationToken& cancel) {
    const ToolRequests request(dispatch, cancel);
    return handler(request, McpParams(arguments));
  };
  return tool;
}

std::string hexText(std::uint64_t value, int digits) {
  static constexpr char DIGITS[] = "0123456789ABCDEF";
  std::string text;
  do {
    text.insert(text.begin(), DIGITS[value & 0xF]);
    value >>= 4;
  } while (value != 0);
  if (static_cast<int>(text.size()) < digits) text.insert(0, static_cast<std::size_t>(digits) - text.size(), '0');
  return text;
}

std::string dollarHex(std::uint64_t value, int digits) { return "$" + hexText(value, digits); }

nlohmann::json cpuState(const ToolRequests& request) {
  const auto result = request("inspector.getState", nlohmann::json{{"module", "cpu"}});
  nlohmann::json fields = nlohmann::json::object();
  if (const auto states = result.find("states"); states != result.end() && states->is_array() && !states->empty()) {
    if (const auto list = states->front().find("fields"); list != states->front().end() && list->is_array()) {
      for (const auto& field : *list) {
        const auto name = field.find("name");
        const auto value = field.find("value");
        if (name != field.end() && name->is_string() && value != field.end()) fields[name->get<std::string>()] = *value;
      }
    }
  }
  if (const auto pc = fields.find("pc"); pc != fields.end() && pc->is_number_integer()) *pc = dollarHex(pc->get<std::uint64_t>(), 4);
  return fields;
}

McpToolResult formatToolResult(const nlohmann::json& result) {
  std::vector<std::string> blocks;
  if (result.is_object()) {
    nlohmann::json rest = result;
    std::vector<std::string> texts;
    for (const char* field : TEXT_FIELDS) {
      if (const auto it = rest.find(field); it != rest.end() && it->is_string()) {
        texts.push_back(it->get<std::string>());
        rest.erase(field);
      }
    }
    if (!rest.empty() || texts.empty()) blocks.push_back(dumpJson(rest));
    blocks.insert(blocks.end(), std::make_move_iterator(texts.begin()), std::make_move_iterator(texts.end()));
  } else {
    blocks.push_back(dumpJson(result));
  }
  std::string text;
  for (const auto& block : blocks) {
    if (!text.empty()) text += "\n\n";
    text += block;
  }
  McpToolResult formatted;
  formatted.content.push_back(mcpText(truncate(text)));
  return formatted;
}

std::vector<std::uint8_t> binaryData(const nlohmann::json& result) {
  const auto it = result.find("data");
  if (it == result.end() || !it->is_binary()) return {};
  const auto& bytes = it->get_binary();
  return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
}

std::vector<std::int64_t> parseHexBytes(const std::string& text) {
  std::vector<std::int64_t> bytes;
  std::size_t index = 0;
  while (index < text.size()) {
    while (index < text.size() && (text[index] == ' ' || text[index] == ',' || text[index] == '\t' || text[index] == '\n' || text[index] == '\r')) ++index;
    if (index >= text.size()) break;
    std::size_t end = index;
    while (end < text.size() && text[end] != ' ' && text[end] != ',' && text[end] != '\t' && text[end] != '\n' && text[end] != '\r') ++end;
    std::string token = text.substr(index, end - index);
    index = end;
    if (token.size() > 2 && token[0] == '0' && (token[1] == 'x' || token[1] == 'X')) token = token.substr(2);
    if (!token.empty() && token.front() == '$') token = token.substr(1);
    if (token.empty() || token.size() > 2) throw shared::SchemaError("hex 里的每个字节写成 1 到 2 位十六进制，如 A9：" + token);
    std::int64_t value = 0;
    for (const char c : token) {
      if (!std::isxdigit(static_cast<unsigned char>(c))) throw shared::SchemaError("hex 里有不是十六进制的字符：" + token);
      value = value * 16 + (std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::tolower(static_cast<unsigned char>(c)) - 'a' + 10);
    }
    bytes.push_back(value);
  }
  return bytes;
}

std::vector<McpTool> buildEmulatorTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  for (auto&& group : {buildRunTools(dispatch), buildInspectTools(dispatch), buildInputTools(dispatch), buildRecordTools(dispatch), buildLoadTools(dispatch), buildMachineTools(dispatch), buildMediaTools(dispatch), buildDiskTools(dispatch), buildRomTools(dispatch), buildTextTools(dispatch), buildTileTools(dispatch), buildDisasmTools(dispatch), buildCompareTools(dispatch), buildSearchTools(dispatch), buildAnalysisTools(dispatch), buildGraphicsTools(dispatch), buildSymbolTools(dispatch)}) {
    for (const auto& tool : group) tools.push_back(tool);
  }
  return tools;
}

}  // namespace ember::infra::debug
