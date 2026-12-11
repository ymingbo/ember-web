/*
 * ------------------------------------------------------------------------
 * 名称：mcp-text-tools.cpp
 * 说明：MCP 游戏文本工具：emu_text（相对搜索找文字、
 *       按码表解码与编码、找指针、按指针表取出全部字符串）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：只组合已有的 inspector.listSpaces 与 inspector.readMemory 请求；
 *       码表（.tbl 格式的文字）直接作为
 *       参数传入，不读文件；没有给码表时按 ASCII 处理。
 * ------------------------------------------------------------------------
 */

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 一次读内存的最大字节数，与读内存请求的上限一致。 */
constexpr std::uint32_t READ_CHUNK = 1048576;
/** 相对搜索文字的最少与最多字符数。 */
constexpr std::size_t RELATIVE_MIN = 3;
constexpr std::size_t RELATIVE_MAX = 64;
/** 默认的空间：卡带 PRG。 */
constexpr const char* DEFAULT_TEXT_SPACE = "cart.prg";
/** 指针表最多读多少项。 */
constexpr std::int64_t MAX_POINTERS = 2048;

/** 一份码表：字节序列与文字的互相对应。 */
struct TextTable {
  /** 字节序列 → 文字。 */
  std::map<std::vector<std::uint8_t>, std::string> decode;
  /** 文字 → 字节序列。 */
  std::map<std::string, std::vector<std::uint8_t>> encode;
  /** 码表里用 /XX 声明的结束字节。 */
  std::set<std::uint8_t> terminators;
  /** 最长的字节序列长度与最长的文字字节数。 */
  std::size_t maxKey{1};
  std::size_t maxText{1};
};

/** 十六进制文字（偶数位）转字节序列；格式不对时返回空。 */
std::vector<std::uint8_t> hexKey(const std::string& text) {
  if (text.empty() || text.size() % 2 != 0 || text.size() > 8) return {};
  std::vector<std::uint8_t> bytes;
  for (std::size_t index = 0; index < text.size(); index += 2) {
    if (!std::isxdigit(static_cast<unsigned char>(text[index])) || !std::isxdigit(static_cast<unsigned char>(text[index + 1]))) return {};
    bytes.push_back(static_cast<std::uint8_t>(std::stoi(text.substr(index, 2), nullptr, 16)));
  }
  return bytes;
}

/** 文字里的 \n 换成换行。 */
std::string unescapeNewline(const std::string& text) {
  std::string result;
  for (std::size_t index = 0; index < text.size(); ++index) {
    if (text[index] == '\\' && index + 1 < text.size() && text[index + 1] == 'n') {
      result.push_back('\n');
      ++index;
    } else {
      result.push_back(text[index]);
    }
  }
  return result;
}

void addEntry(TextTable& table, std::vector<std::uint8_t> key, const std::string& text) {
  table.maxKey = std::max(table.maxKey, key.size());
  table.maxText = std::max(table.maxText, text.size());
  table.encode.emplace(text, key);
  table.decode.emplace(std::move(key), text);
}

/** 解析 .tbl 格式的码表：每行 HEX=文字；/HEX 声明结束字节；其余行忽略。 */
TextTable parseTable(const std::string& source) {
  TextTable table;
  std::size_t lineStart = 0;
  int lineNumber = 0;
  while (lineStart <= source.size()) {
    std::size_t lineEnd = source.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = source.size();
    std::string line = source.substr(lineStart, lineEnd - lineStart);
    lineStart = lineEnd + 1;
    ++lineNumber;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    if (line.front() == '/') {
      const auto key = hexKey(line.substr(1));
      if (key.size() != 1) throw shared::SchemaError("码表第 " + std::to_string(lineNumber) + " 行：/ 后面要跟一个字节的十六进制，如 /00");
      table.terminators.insert(key.front());
      continue;
    }
    const auto equal = line.find('=');
    if (equal == std::string::npos) continue;
    const auto key = hexKey(line.substr(0, equal));
    if (key.empty()) {
      if (line.front() == '*' || line.front() == '$' || line.front() == '!' || line.front() == '(') continue;
      throw shared::SchemaError("码表第 " + std::to_string(lineNumber) + " 行：= 前面要是偶数位十六进制（最长 4 字节）");
    }
    const std::string text = unescapeNewline(line.substr(equal + 1));
    if (!text.empty()) addEntry(table, key, text);
  }
  if (table.decode.empty()) throw shared::SchemaError("码表里没有任何 HEX=文字 的行");
  return table;
}

/** 内置的 ASCII 码表：字节 0x20 到 0x7E 对应同码的字符。 */
TextTable asciiTable() {
  TextTable table;
  for (int code = 0x20; code < 0x7F; ++code) addEntry(table, {static_cast<std::uint8_t>(code)}, std::string(1, static_cast<char>(code)));
  return table;
}

/** 参数里的码表；没给时用 ASCII。 */
TextTable tableFrom(const McpParams& params) {
  const auto source = params.optionalString("table");
  return source.has_value() && !source->empty() ? parseTable(*source) : asciiTable();
}

/** terminator 参数里的结束字节（十六进制，空格分隔），加上码表里声明的。 */
std::set<std::uint8_t> terminatorsFrom(const McpParams& params, const TextTable& table) {
  std::set<std::uint8_t> result = table.terminators;
  if (const auto text = params.optionalString("terminator"); text.has_value() && !text->empty()) {
    for (const std::int64_t value : parseHexBytes(*text)) result.insert(static_cast<std::uint8_t>(value));
  }
  return result;
}

/** 按码表把字节解成文字；结束字节写成 <END> 加换行（stopAtEnd 时在结束字节处停止，不输出它）。 */
std::string decodeBytes(const std::vector<std::uint8_t>& bytes, const TextTable& table, const std::set<std::uint8_t>& terminators, bool stopAtEnd) {
  std::string text;
  std::size_t pos = 0;
  while (pos < bytes.size()) {
    if (terminators.contains(bytes[pos])) {
      if (stopAtEnd) break;
      text += "<END>\n";
      ++pos;
      continue;
    }
    bool matched = false;
    for (std::size_t length = std::min(table.maxKey, bytes.size() - pos); length >= 1 && !matched; --length) {
      const auto found = table.decode.find(std::vector<std::uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(pos), bytes.begin() + static_cast<std::ptrdiff_t>(pos + length)));
      if (found != table.decode.end()) {
        text += found->second;
        pos += length;
        matched = true;
      }
    }
    if (!matched) {
      text += "[" + hexText(bytes[pos], 2) + "]";
      ++pos;
    }
  }
  return text;
}

/** 按码表把文字编成字节：每处取最长匹配；[XX] 直接写成这个字节；码表里没有的字符报错。 */
std::vector<std::uint8_t> encodeText(const std::string& text, const TextTable& table) {
  std::vector<std::uint8_t> bytes;
  std::size_t pos = 0;
  while (pos < text.size()) {
    if (text[pos] == '[' && pos + 3 < text.size() + 0 && text[pos + 3] == ']') {
      const auto key = hexKey(text.substr(pos + 1, 2));
      if (key.size() == 1) {
        bytes.push_back(key.front());
        pos += 4;
        continue;
      }
    }
    bool matched = false;
    for (std::size_t length = std::min(table.maxText, text.size() - pos); length >= 1 && !matched; --length) {
      const auto found = table.encode.find(text.substr(pos, length));
      if (found != table.encode.end()) {
        bytes.insert(bytes.end(), found->second.begin(), found->second.end());
        pos += length;
        matched = true;
      }
    }
    if (!matched) {
      std::size_t charLength = 1;
      while (pos + charLength < text.size() && (static_cast<unsigned char>(text[pos + charLength]) & 0xC0) == 0x80) ++charLength;
      throw shared::SchemaError("码表里没有这个字符：" + text.substr(pos, charLength) + "（第 " + std::to_string(pos) + " 个字节处）；要写原始字节用 [XX]");
    }
  }
  return bytes;
}

std::string bytesHex(const std::vector<std::uint8_t>& bytes) {
  std::string text;
  for (const std::uint8_t byte : bytes) {
    if (!text.empty()) text += ' ';
    text += hexText(byte, 2);
  }
  return text;
}

/** 空间的大小；没有这个空间时抛出错误。 */
std::uint32_t spaceSize(const ToolRequests& request, const std::string& space) {
  const auto result = request("inspector.listSpaces");
  if (const auto it = result.find("spaces"); it != result.end() && it->is_array()) {
    for (const json& item : *it) {
      if (item.value("id", std::string()) == space) return item.value("size", 0U);
    }
  }
  throw shared::SchemaError("没有这个内存空间：" + space + "（用 emu_memory 的 spaces 或 emu_rom 的 status 查看）");
}

/** 读一段内存，超过一次上限时分段读。 */
std::vector<std::uint8_t> readBytes(const ToolRequests& request, const std::string& space, std::uint32_t address, std::uint32_t length) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(length);
  std::uint32_t done = 0;
  while (done < length) {
    const std::uint32_t count = std::min(READ_CHUNK, length - done);
    const auto chunk = binaryData(request("inspector.readMemory", json{{"space", space}, {"address", address + done}, {"length", count}}));
    if (chunk.size() != count) throw shared::SchemaError("读到的字节数与要求的不一致");
    bytes.insert(bytes.end(), chunk.begin(), chunk.end());
    done += count;
  }
  return bytes;
}

/** 起始地址与长度：长度省略时到空间末尾；超出空间时抛出错误。 */
std::pair<std::uint32_t, std::uint32_t> rangeOf(const ToolRequests& request, const McpParams& params, const std::string& space) {
  const std::uint32_t size = spaceSize(request, space);
  const std::uint32_t address = params.optionalAddress("address", 0xFFFFFFFF).value_or(0);
  if (address >= size) throw shared::SchemaError("address 超出空间 " + space + "（大小 " + std::to_string(size) + " 字节）");
  const auto length = params.optionalInteger("length", 1, 16'777'216);
  const std::uint32_t available = size - address;
  const std::uint32_t wanted = length.has_value() ? static_cast<std::uint32_t>(*length) : available;
  return {address, std::min(wanted, available)};
}

/** 偏移写成十六进制：超过 16 位用 6 位。 */
std::string offsetText(std::uint64_t value) { return dollarHex(value, value > 0xFFFF ? 6 : 4); }

// ------------------------------------------------------------------ relative

McpToolResult relativeAction(const ToolRequests& request, const McpParams& params, const std::string& space) {
  const std::string text = params.requireString("text");
  if (text.size() < RELATIVE_MIN || text.size() > RELATIVE_MAX) throw shared::SchemaError("相对搜索的 text 要有 3 到 64 个字符（太短会找到一大堆），用游戏里出现过的一个词");
  const auto [address, length] = rangeOf(request, params, space);
  const auto limit = static_cast<std::size_t>(params.optionalInteger("limit", 1, 200).value_or(30));
  std::vector<int> deltas;
  for (std::size_t index = 0; index + 1 < text.size(); ++index) deltas.push_back(static_cast<unsigned char>(text[index + 1]) - static_cast<unsigned char>(text[index]));

  std::vector<json> matches;
  std::size_t total = 0;
  const std::size_t window = text.size();
  std::uint32_t start = 0;
  while (start < length) {
    const std::uint32_t count = std::min(READ_CHUNK, length - start);
    const std::uint32_t extra = std::min<std::uint32_t>(static_cast<std::uint32_t>(window - 1), length - start - count);
    const auto bytes = readBytes(request, space, address + start, count + extra);
    for (std::size_t index = 0; index < count && index + window <= bytes.size(); ++index) {
      bool same = true;
      for (std::size_t k = 0; k < deltas.size() && same; ++k) same = static_cast<int>(bytes[index + k + 1]) - static_cast<int>(bytes[index + k]) == deltas[k];
      if (!same) continue;
      ++total;
      if (matches.size() >= limit) continue;
      const std::vector<std::uint8_t> found(bytes.begin() + static_cast<std::ptrdiff_t>(index), bytes.begin() + static_cast<std::ptrdiff_t>(index + window));
      std::string table;
      std::set<char> seen;
      for (std::size_t k = 0; k < text.size(); ++k) {
        if (!seen.insert(text[k]).second) continue;
        if (!table.empty()) table += "\n";
        table += hexText(found[k], 2) + "=" + text[k];
      }
      matches.push_back(json{{"offset", offsetText(address + start + index)},
                             {"bytes", bytesHex(found)},
                             {"shift", static_cast<int>(found.front()) - static_cast<int>(static_cast<unsigned char>(text.front()))},
                             {"table", table}});
    }
    start += count;
  }
  std::string summary = "相对搜索的原理：只看相邻字母的字节差，不用知道码表。shift 是“字节值减去 ASCII 码”，字母连续排列的码表里，同一类字母（大写或小写）都用这个 shift，如 shift=-0x37 就是 A=0x0A。table 是这个词用到的字符的 .tbl 码表行，可以直接传给 decode 的 table 参数。";
  return formatToolResult(json{{"action", "relative"}, {"space", space}, {"total", total}, {"shown", matches.size()}, {"matches", matches}, {"text", summary}});
}

// ------------------------------------------------------------------ decode / encode

McpToolResult decodeAction(const ToolRequests& request, const McpParams& params, const std::string& space) {
  const std::uint32_t size = spaceSize(request, space);
  const std::uint32_t address = params.optionalAddress("address", 0xFFFFFFFF).value_or(0);
  if (address >= size) throw shared::SchemaError("address 超出空间 " + space + "（大小 " + std::to_string(size) + " 字节）");
  const auto wanted = static_cast<std::uint32_t>(params.optionalInteger("length", 1, 65536).value_or(256));
  const std::uint32_t length = std::min(wanted, size - address);
  const TextTable table = tableFrom(params);
  const auto terminators = terminatorsFrom(params, table);
  const auto bytes = readBytes(request, space, address, length);
  return formatToolResult(json{{"action", "decode"}, {"space", space}, {"address", offsetText(address)}, {"length", length}, {"text", decodeBytes(bytes, table, terminators, false)}});
}

McpToolResult encodeAction(const McpParams& params) {
  const std::string text = params.requireString("text");
  const TextTable table = tableFrom(params);
  auto bytes = encodeText(text, table);
  if (const auto end = params.optionalString("terminator"); end.has_value() && !end->empty()) {
    for (const std::int64_t value : parseHexBytes(*end)) bytes.push_back(static_cast<std::uint8_t>(value));
  }
  return formatToolResult(json{{"action", "encode"}, {"length", bytes.size()}, {"hex", bytesHex(bytes)}});
}

// ------------------------------------------------------------------ pointers

/** 指针值减文字偏移的 base：整数（可以是负数）或十六进制文字；没给时为 0。 */
std::int64_t baseOf(const McpParams& params) {
  const json* value = params.find("base");
  if (value == nullptr) return 0;
  if (value->is_string()) return static_cast<std::int64_t>(mcpToAddress(*value, "base", 0xFFFFFFFF));
  if (value->is_number_integer() && value->get<std::int64_t>() >= -16'777'216 && value->get<std::int64_t>() <= 16'777'216) return value->get<std::int64_t>();
  throw shared::SchemaError("参数 base 必须是 -16777216 到 16777216 的整数，或 $8000 这样的十六进制文字");
}

/** 要找的指针值：给了 value 就用它，否则用 target 加 base。 */
std::uint32_t pointerValue(const McpParams& params, std::uint32_t maxValue) {
  const auto value = params.optionalAddress("value", maxValue);
  if (value.has_value()) return *value;
  const auto target = params.optionalAddress("target", 0xFFFFFFFF);
  if (!target.has_value()) throw shared::SchemaError("pointers 要给 value（要找的指针值，如 $9A3C），或 target（文字在空间里的偏移）加 base（指针值减偏移，默认 0）");
  const std::int64_t result = static_cast<std::int64_t>(*target) + baseOf(params);
  if (result < 0 || result > static_cast<std::int64_t>(maxValue)) throw shared::SchemaError("target 加 base 超出指针能表示的范围");
  return static_cast<std::uint32_t>(result);
}

McpToolResult pointersAction(const ToolRequests& request, const McpParams& params, const std::string& space) {
  const auto size = static_cast<int>(params.optionalInteger("size", 2, 3).value_or(2));
  const bool bigEndian = params.optionalBoolean("bigEndian", false);
  const std::uint32_t value = pointerValue(params, size == 2 ? 0xFFFF : 0xFFFFFF);
  std::vector<std::int64_t> pattern;
  for (int index = 0; index < size; ++index) {
    const int shift = 8 * (bigEndian ? size - 1 - index : index);
    pattern.push_back((value >> shift) & 0xFF);
  }
  json body{{"space", space}, {"pattern", pattern}, {"limit", 100}};
  if (const auto address = params.optionalAddress("address", 0xFFFFFFFF)) body["address"] = *address;
  if (const auto length = params.optionalInteger("length", 1, 16'777'216)) body["length"] = *length;
  const auto found = request("inspector.findMemory", body);
  std::string lines;
  std::size_t shown = 0;
  if (const auto it = found.find("addresses"); it != found.end() && it->is_array()) {
    const std::uint32_t spaceBytes = spaceSize(request, space);
    for (const json& item : *it) {
      const auto hit = item.get<std::uint32_t>();
      const std::uint32_t around = std::min<std::uint32_t>(static_cast<std::uint32_t>(size * 4), spaceBytes - hit);
      const auto bytes = readBytes(request, space, hit, around);
      std::string words;
      for (std::size_t offset = 0; offset + static_cast<std::size_t>(size) <= bytes.size(); offset += static_cast<std::size_t>(size)) {
        std::uint32_t word = 0;
        for (int index = 0; index < size; ++index) word |= static_cast<std::uint32_t>(bytes[offset + static_cast<std::size_t>(index)]) << (8 * (bigEndian ? size - 1 - index : index));
        words += " " + dollarHex(word, size * 2);
      }
      if (!lines.empty()) lines += "\n";
      lines += offsetText(hit) + "  接着的几项指针：" + words;
      if (++shown >= 40) break;
    }
  }
  return formatToolResult(json{{"action", "pointers"}, {"space", space}, {"value", dollarHex(value, size * 2)}, {"total", found.value("total", 0)}, {"shown", shown}, {"text", lines}});
}

// ------------------------------------------------------------------ extract

McpToolResult extractAction(const ToolRequests& request, const McpParams& params, const std::string& space) {
  const auto count = params.optionalInteger("count", 1, MAX_POINTERS);
  if (!count.has_value()) throw shared::SchemaError("extract 要给 count（指针个数，最多 2048）和 address（指针表在空间里的偏移）");
  const std::uint32_t size = spaceSize(request, space);
  const std::uint32_t tableAddress = params.optionalAddress("address", 0xFFFFFFFF).value_or(0);
  const auto width = static_cast<std::size_t>(params.optionalInteger("size", 2, 3).value_or(2));
  const bool bigEndian = params.optionalBoolean("bigEndian", false);
  const std::int64_t base = baseOf(params);
  const std::string textSpace = params.optionalString("textSpace").value_or(space);
  const auto maxLength = static_cast<std::uint32_t>(params.optionalInteger("maxLength", 1, 4096).value_or(128));
  const std::uint32_t textSize = textSpace == space ? size : spaceSize(request, textSpace);
  const TextTable table = tableFrom(params);
  const auto terminators = terminatorsFrom(params, table);
  if (terminators.empty()) throw shared::SchemaError("extract 要知道字符串在哪里结束：用 terminator 给结束字节（如 \"00\"），或在码表里写 /00");
  const std::uint64_t tableBytes = static_cast<std::uint64_t>(*count) * width;
  if (tableAddress >= size || tableBytes > size - tableAddress) throw shared::SchemaError("指针表超出空间 " + space);
  const auto raw = readBytes(request, space, tableAddress, static_cast<std::uint32_t>(tableBytes));
  std::string lines;
  std::size_t invalid = 0;
  for (std::int64_t index = 0; index < *count; ++index) {
    std::uint32_t pointer = 0;
    for (std::size_t part = 0; part < width; ++part) pointer |= static_cast<std::uint32_t>(raw[static_cast<std::size_t>(index) * width + part]) << (8 * (bigEndian ? width - 1 - part : part));
    const std::int64_t offset = static_cast<std::int64_t>(pointer) - base;
    if (!lines.empty()) lines += "\n";
    lines += "#" + std::to_string(index) + "  " + dollarHex(pointer, static_cast<int>(width * 2)) + " -> ";
    if (offset < 0 || offset >= textSize) {
      lines += "(指向空间之外，base 可能不对)";
      ++invalid;
      continue;
    }
    const std::uint32_t length = std::min<std::uint32_t>(maxLength, textSize - static_cast<std::uint32_t>(offset));
    const auto bytes = readBytes(request, textSpace, static_cast<std::uint32_t>(offset), length);
    lines += offsetText(static_cast<std::uint64_t>(offset)) + "  " + decodeBytes(bytes, table, terminators, true);
  }
  return formatToolResult(json{{"action", "extract"}, {"space", space}, {"count", *count}, {"outOfRange", invalid}, {"text", lines}});
}

McpToolResult textTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.optionalEnum("action", {"relative", "decode", "encode", "pointers", "extract"});
  if (!action) throw shared::SchemaError("要给 action（relative、decode、encode、pointers、extract）");
  const std::string space = params.optionalString("space").value_or(DEFAULT_TEXT_SPACE);
  if (*action == "relative") return relativeAction(request, params, space);
  if (*action == "decode") return decodeAction(request, params, space);
  if (*action == "encode") return encodeAction(params);
  if (*action == "pointers") return pointersAction(request, params, space);
  return extractAction(request, params, space);
}

}  // namespace

std::vector<McpTool> buildTextTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_TEXT, dispatch, textTool));
  return tools;
}

}  // namespace ember::infra::debug
