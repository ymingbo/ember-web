/*
 * ------------------------------------------------------------------------
 * 名称：mcp-disasm-tools.cpp
 * 说明：MCP 反汇编与代码研究工具：
 *       emu_disasm（按标记把整块 PRG 反汇编成源文件、静态找谁引用了某个地址）、
 *       emu_banks（记录 bank 映射在运行中的变化）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：整块反汇编由核心完成；静态找引用在工具里读 PRG 字节扫描；bank 记录按帧采样地址映射。
 * ------------------------------------------------------------------------
 */

#include <algorithm>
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
/** 静态找引用时默认与最多返回的个数。 */
constexpr std::int64_t DEFAULT_XREF_LIMIT = 100;
/** bank 记录里最多记多少次变化。 */
constexpr std::size_t MAX_BANK_CHANGES = 200;

/** 一个使用 16 位绝对地址的操作码。 */
struct AbsoluteOpcode {
  const char* mnemonic;
  const char* indexing;
  const char* kind;
};

/** 全部使用 16 位绝对地址（含 ,X ,Y 与间接）的官方操作码。 */
const std::map<std::uint8_t, AbsoluteOpcode>& absoluteOpcodes() {
  static const std::map<std::uint8_t, AbsoluteOpcode> TABLE = {
      {0x20, {"JSR", "", "call"}},   {0x4C, {"JMP", "", "jump"}},   {0x6C, {"JMP", "()", "jump"}},  {0xAD, {"LDA", "", "read"}},   {0xAE, {"LDX", "", "read"}},   {0xAC, {"LDY", "", "read"}},
      {0x2C, {"BIT", "", "read"}},   {0xCD, {"CMP", "", "read"}},   {0xEC, {"CPX", "", "read"}},   {0xCC, {"CPY", "", "read"}},   {0x6D, {"ADC", "", "read"}},   {0xED, {"SBC", "", "read"}},
      {0x2D, {"AND", "", "read"}},   {0x0D, {"ORA", "", "read"}},   {0x4D, {"EOR", "", "read"}},   {0xBD, {"LDA", ",X", "read"}}, {0xB9, {"LDA", ",Y", "read"}}, {0xBE, {"LDX", ",Y", "read"}},
      {0xBC, {"LDY", ",X", "read"}}, {0x1D, {"ORA", ",X", "read"}}, {0x3D, {"AND", ",X", "read"}}, {0x5D, {"EOR", ",X", "read"}}, {0x7D, {"ADC", ",X", "read"}}, {0xDD, {"CMP", ",X", "read"}},
      {0xFD, {"SBC", ",X", "read"}}, {0x19, {"ORA", ",Y", "read"}}, {0x39, {"AND", ",Y", "read"}}, {0x59, {"EOR", ",Y", "read"}}, {0x79, {"ADC", ",Y", "read"}}, {0xD9, {"CMP", ",Y", "read"}},
      {0xF9, {"SBC", ",Y", "read"}}, {0x8D, {"STA", "", "write"}},   {0x8E, {"STX", "", "write"}},   {0x8C, {"STY", "", "write"}},   {0x9D, {"STA", ",X", "write"}}, {0x99, {"STA", ",Y", "write"}},
      {0xEE, {"INC", "", "modify"}}, {0xCE, {"DEC", "", "modify"}}, {0x0E, {"ASL", "", "modify"}}, {0x4E, {"LSR", "", "modify"}}, {0x2E, {"ROL", "", "modify"}}, {0x6E, {"ROR", "", "modify"}},
      {0xFE, {"INC", ",X", "modify"}}, {0xDE, {"DEC", ",X", "modify"}}, {0x1E, {"ASL", ",X", "modify"}}, {0x3E, {"ROL", ",X", "modify"}}, {0x5E, {"LSR", ",X", "modify"}}, {0x7E, {"ROR", ",X", "modify"}}};
  return TABLE;
}

/** 偏移写成十六进制：超过 16 位用 6 位。 */
std::string offsetText(std::uint64_t value) { return dollarHex(value, value > 0xFFFF ? 6 : 4); }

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

// ------------------------------------------------------------------ emu_disasm

McpToolResult sourceAction(const ToolRequests& request, const McpParams& params) {
  json body{{"file", params.requireString("file")}};
  if (const auto cdl = params.optionalString("cdl"); cdl.has_value() && !cdl->empty()) body["cdl"] = *cdl;
  if (const auto org = params.optionalAddress("org")) body["org"] = *org;
  if (const auto bankSize = params.optionalInteger("bankSize", 256, 65536)) body["bankSize"] = *bankSize;
  if (const auto last = params.optionalAddress("lastBankOrg")) body["lastBankOrg"] = *last;
  json result = request("inspector.romDisassemble", body);
  result["action"] = "source";
  return formatToolResult(result);
}

McpToolResult xrefAction(const ToolRequests& request, const McpParams& params) {
  const auto target = params.optionalAddress("target");
  if (!target.has_value()) throw shared::SchemaError("xref 要给 target（要查谁引用它的 CPU 地址，如 $C123）");
  const std::string space = params.optionalString("space").value_or("cart.prg");
  const auto kind = params.enumOr("kind", {"any", "call", "jump", "read", "write", "modify"}, "any");
  const auto limit = static_cast<std::size_t>(params.optionalInteger("limit", 1, 1000).value_or(DEFAULT_XREF_LIMIT));
  const std::uint32_t size = spaceSize(request, space);
  const std::uint32_t address = params.optionalAddress("address", 0xFFFFFFFF).value_or(0);
  if (address >= size) throw shared::SchemaError("address 超出空间 " + space + "（大小 " + std::to_string(size) + " 字节）");
  const auto wanted = params.optionalInteger("length", 1, 16'777'216);
  const std::uint32_t length = std::min<std::uint32_t>(wanted.has_value() ? static_cast<std::uint32_t>(*wanted) : size - address, size - address);

  const auto& table = absoluteOpcodes();
  std::size_t total = 0;
  std::string lines;
  std::map<std::string, std::size_t> byKind;
  std::uint32_t start = 0;
  while (start < length) {
    const std::uint32_t count = std::min(READ_CHUNK, length - start);
    // 多读两个字节，跨块边界的指令不漏
    const std::uint32_t extra = std::min<std::uint32_t>(2, length - start - count);
    const auto bytes = binaryData(request("inspector.readMemory", json{{"space", space}, {"address", address + start}, {"length", count + extra}}));
    for (std::size_t index = 0; index < count && index + 2 < bytes.size(); ++index) {
      const auto found = table.find(bytes[index]);
      if (found == table.end()) continue;
      const auto operand = static_cast<std::uint32_t>(bytes[index + 1] | (bytes[index + 2] << 8));
      if (operand != *target) continue;
      if (kind != "any" && kind != found->second.kind) continue;
      ++total;
      ++byKind[found->second.kind];
      if (total > limit) continue;
      if (!lines.empty()) lines += "\n";
      const std::string indexing = found->second.indexing;
      const std::string operandText = indexing == "()" ? "(" + dollarHex(operand, 4) + ")" : dollarHex(operand, 4) + indexing;
      lines += offsetText(address + start + index) + "  " + found->second.mnemonic + " " + operandText + "  " + found->second.kind;
    }
    start += count;
  }
  json kinds = json::object();
  for (const auto& [name, count] : byKind) kinds[name] = count;
  const std::string note = "静态扫描：把每个字节都当作可能的操作码，所以数据里碰巧相同的字节也会命中；有代码标记（CDL）时用 source 生成的源文件里的标号核对更可靠。偏移是在 " + space + " 里的位置，不是 CPU 地址。";
  return formatToolResult(json{{"action", "xref"}, {"target", dollarHex(*target, 4)}, {"space", space}, {"total", total}, {"shown", std::min(total, limit)}, {"byKind", kinds}, {"text", lines + (lines.empty() ? "" : "\n") + note}});
}

McpToolResult disasmTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"source", "xref"}, "source");
  return action == "source" ? sourceAction(request, params) : xrefAction(request, params);
}

// ------------------------------------------------------------------ emu_banks

/** 把 CPU 地址映射写成一行行文字：只留落在存储区里的段。 */
std::vector<std::string> mapLines(const json& result) {
  std::vector<std::string> lines;
  if (const auto it = result.find("ranges"); it != result.end() && it->is_array()) {
    for (const json& range : *it) {
      const auto region = range.value("region", std::string());
      if (region.empty()) continue;
      const auto first = range.value("first", std::int64_t{0});
      const auto last = range.value("last", std::int64_t{0});
      lines.push_back(dollarHex(static_cast<std::uint64_t>(first), 4) + "-" + dollarHex(static_cast<std::uint64_t>(last), 4) + "  " + region + " + " + offsetText(static_cast<std::uint64_t>(range.value("offset", std::int64_t{0}))));
    }
  }
  return lines;
}

McpToolResult banksTool(const ToolRequests& request, const McpParams& params) {
  const auto frames = params.optionalInteger("frames", 1, 100'000).value_or(600);
  const auto step = params.optionalInteger("step", 1, 600).value_or(1);
  const auto first = params.optionalAddress("address").value_or(0x8000);
  const auto last = params.optionalAddress("endAddress").value_or(0xFFFF);
  const auto granularity = params.optionalInteger("granularity", 1, 4096).value_or(1024);
  if (last < first) throw shared::SchemaError("endAddress 不能小于 address");
  const json mapBody{{"space", "cpu"}, {"address", first}, {"length", last - first + 1}, {"granularity", granularity}};

  auto previous = mapLines(request("inspector.memoryMap", mapBody));
  std::string text = "第 0 帧（开始时）：\n";
  for (const auto& line : previous) text += "  " + line + "\n";
  std::int64_t elapsed = 0;
  std::size_t changes = 0;
  std::string stopped = "completed";
  while (elapsed < frames && changes < MAX_BANK_CHANGES) {
    const auto count = std::min(step, frames - elapsed);
    const auto run = request("runtime.run", json{{"frames", count}, {"wait", true}});
    elapsed += run.value("frames", std::int64_t{0});
    stopped = run.value("stopped", std::string("completed"));
    const auto current = mapLines(request("inspector.memoryMap", mapBody));
    if (current != previous) {
      ++changes;
      text += "第 " + std::to_string(elapsed) + " 帧映射变了，新的段：\n";
      const std::set<std::string> before(previous.begin(), previous.end());
      for (const auto& line : current) {
        if (!before.contains(line)) text += "  " + line + "\n";
      }
      previous = current;
    }
    if (stopped != "completed") break;
  }
  return formatToolResult(json{{"action", "log"}, {"frames", elapsed}, {"changes", changes}, {"stopped", stopped}, {"text", text}});
}

}  // namespace

std::vector<McpTool> buildDisasmTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_DISASM, dispatch, disasmTool));
  tools.push_back(makeEmulatorTool(TOOL_BANKS, dispatch, banksTool));
  return tools;
}

}  // namespace ember::infra::debug
