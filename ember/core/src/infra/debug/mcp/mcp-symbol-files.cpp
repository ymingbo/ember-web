/*
 * ------------------------------------------------------------------------
 * 名称：mcp-symbol-files.cpp
 * 说明：符号文件的解析的实现，见 mcp-symbol-files.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-symbol-files.hpp"

#include <cctype>
#include <optional>

namespace ember::infra::debug {

namespace {

constexpr std::uint32_t MAX_ADDRESS = 0xFFFF;

bool isHex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

/** 解析纯十六进制数字文字；太长或有别的字符时为空。 */
std::optional<std::uint32_t> parseHexDigits(std::string_view text) {
  if (text.empty() || text.size() > 8) return std::nullopt;
  std::uint32_t value = 0;
  for (const char c : text) {
    if (!isHex(c)) return std::nullopt;
    value = value * 16 + static_cast<std::uint32_t>(std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::tolower(static_cast<unsigned char>(c)) - 'a' + 10);
  }
  return value;
}

/** 解析 $C000、0xC000 或恰好 4 位的 C000。 */
std::optional<std::uint32_t> parseAddressToken(std::string_view token) {
  if (!token.empty() && token.front() == '$') return parseHexDigits(token.substr(1));
  if (token.size() > 2 && token[0] == '0' && (token[1] == 'x' || token[1] == 'X')) return parseHexDigits(token.substr(2));
  if (token.size() == 4) return parseHexDigits(token);
  return std::nullopt;
}

bool isNameStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '.' || c == '@'; }

bool isName(std::string_view token) {
  if (token.empty() || !isNameStart(token.front())) return false;
  for (const char c : token) {
    if (!(std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '.' || c == '@' || c == '$')) return false;
  }
  return true;
}

/** 一行按空白、等号、冒号、逗号切成词。 */
std::vector<std::string> tokens(std::string_view line) {
  std::vector<std::string> result;
  std::string current;
  for (const char c : line) {
    if (c == ' ' || c == '\t' || c == '=' || c == ':' || c == ',') {
      if (!current.empty()) result.push_back(std::move(current));
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty()) result.push_back(std::move(current));
  return result;
}

/** 把内容切成行（去掉行尾的回车）。 */
std::vector<std::string_view> lines(std::string_view content) {
  std::vector<std::string_view> result;
  std::size_t start = 0;
  while (start <= content.size()) {
    std::size_t end = content.find('\n', start);
    if (end == std::string_view::npos) end = content.size();
    std::string_view line = content.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    result.push_back(line);
    start = end + 1;
  }
  return result;
}

std::string_view trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

/** cc65 调试信息的一行 sym：名字与值；只收标号，以及值不小于 $100 的常量。 */
std::optional<ParsedSymbol> parseDbgLine(std::string_view line) {
  if (line.substr(0, 4) != "sym\t" && line.substr(0, 4) != "sym ") return std::nullopt;
  const auto field = [&](std::string_view key) -> std::optional<std::string> {
    const std::string needle = std::string(key) + "=";
    std::size_t at = line.find(needle);
    while (at != std::string_view::npos && at > 0 && line[at - 1] != ',' && line[at - 1] != '\t' && line[at - 1] != ' ') at = line.find(needle, at + 1);
    if (at == std::string_view::npos) return std::nullopt;
    at += needle.size();
    if (at < line.size() && line[at] == '"') {
      const std::size_t end = line.find('"', at + 1);
      if (end == std::string_view::npos) return std::nullopt;
      return std::string(line.substr(at + 1, end - at - 1));
    }
    std::size_t end = line.find(',', at);
    if (end == std::string_view::npos) end = line.size();
    return std::string(line.substr(at, end - at));
  };
  const auto name = field("name");
  const auto value = field("val");
  const auto type = field("type");
  if (!name || !value || !type || name->empty()) return std::nullopt;
  const auto address = parseAddressToken(*value);
  if (!address || *address > MAX_ADDRESS) return std::nullopt;
  if (*type != "lab" && !(*type == "equ" && *address >= 0x100)) return std::nullopt;
  return ParsedSymbol{*name, *address};
}

/** VICE 标号：al 00C000 .name 或 al C:C000 .name。 */
std::optional<ParsedSymbol> parseViceLine(std::string_view line) {
  const auto parts = tokens(line);
  if (parts.size() < 3 || parts[0] != "al") return std::nullopt;
  std::string_view addressText = parts[1];
  // al C:C000 .name 里的 C: 被按冒号切开了：parts[1] 是 C，parts[2] 是 C000，名字在 parts[3]。
  std::size_t nameIndex = 2;
  if (parts.size() >= 4 && parts[1].size() == 1) {
    addressText = parts[2];
    nameIndex = 3;
  }
  const auto address = parseHexDigits(addressText);
  if (!address || *address > MAX_ADDRESS) return std::nullopt;
  std::string name = parts[nameIndex];
  if (!name.empty() && name.front() == '.') name.erase(name.begin());
  if (name.empty()) return std::nullopt;
  return ParsedSymbol{std::move(name), *address};
}

/** 通用文本：一行里有一个名字和一个地址，顺序不限，可以有 =、:、equ、.equ。 */
std::optional<ParsedSymbol> parseTextLine(std::string_view rawLine) {
  std::string_view line = rawLine;
  for (const char marker : {';', '#'}) {
    if (const auto at = line.find(marker); at != std::string_view::npos && !(marker == '#' && at > 0 && (line[at - 1] == ' ' || line[at - 1] == '=') && at + 1 < line.size() && isHex(line[at + 1]))) line = line.substr(0, at);
  }
  if (const auto at = line.find("//"); at != std::string_view::npos) line = line.substr(0, at);
  std::optional<std::uint32_t> address;
  std::string name;
  for (const std::string& token : tokens(line)) {
    if (token == "equ" || token == ".equ" || token == "EQU" || token == ".EQU" || token == "=") continue;
    if (const auto parsed = parseAddressToken(token); parsed && !address) {
      address = parsed;
      continue;
    }
    if (name.empty() && isName(token)) name = token;
  }
  if (!address || name.empty() || *address > MAX_ADDRESS) return std::nullopt;
  return ParsedSymbol{std::move(name), *address};
}

}  // namespace

ParsedSymbols parseSymbolFile(std::string_view content, std::string_view format) {
  ParsedSymbols result;
  const auto all = lines(content);
  std::string chosen(format);
  if (chosen == "auto" || chosen.empty()) {
    chosen = "text";
    for (const auto line : all) {
      if (line.substr(0, 4) == "sym\t" || line.substr(0, 8) == "version\t") {
        chosen = "dbg";
        break;
      }
      if (line.substr(0, 3) == "al ") {
        chosen = "vice";
        break;
      }
    }
  }
  result.format = chosen;
  for (const auto raw : all) {
    const auto line = trim(raw);
    if (line.empty()) continue;
    std::optional<ParsedSymbol> symbol;
    if (chosen == "dbg") {
      if (line.substr(0, 3) != "sym") continue;
      symbol = parseDbgLine(line);
    } else if (chosen == "vice") {
      symbol = parseViceLine(line);
    } else {
      symbol = parseTextLine(line);
    }
    if (symbol) result.symbols.push_back(std::move(*symbol));
    else ++result.skipped;
  }
  return result;
}

}  // namespace ember::infra::debug
