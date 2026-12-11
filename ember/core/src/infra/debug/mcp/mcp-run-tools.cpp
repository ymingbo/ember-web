/*
 * ------------------------------------------------------------------------
 * 名称：mcp-run-tools.cpp
 * 说明：MCP 运行类模拟器工具：emu_run（按授权量运行）、emu_step（单步）、emu_break（断点）、
 *       emu_speed（运行速度与声音方式）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：运行与单步返回时机器总是暂停的，并带上 CPU 的状态；运行被断点打断时 stopped 为 breakpoint。
 * ------------------------------------------------------------------------
 */

#include <initializer_list>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 不给授权量时运行的帧数。 */
constexpr std::int64_t DEFAULT_RUN_FRAMES = 60;

/** 把结果里指定的字段复制出来；结果里没有的字段跳过。 */
void copyFields(const json& from, json& to, std::initializer_list<const char*> names) {
  for (const char* name : names) {
    if (const auto it = from.find(name); it != from.end()) to[name] = *it;
  }
}

McpToolResult runTool(const ToolRequests& request, const McpParams& params) {
  const auto frames = params.optionalInteger("frames", 1, 10'000'000);
  const auto cycles = params.optionalInteger("cycles", 1, 100'000'000'000);
  const auto instructions = params.optionalInteger("instructions", 1, 100'000'000'000);
  const auto scanlines = params.optionalInteger("scanlines", 1, 1'000'000'000);
  const int given = static_cast<int>(frames.has_value()) + static_cast<int>(cycles.has_value()) + static_cast<int>(instructions.has_value()) + static_cast<int>(scanlines.has_value());
  if (given > 1) throw shared::SchemaError("frames、cycles、instructions、scanlines 只能给一个");

  json quota = json::object();
  if (cycles) quota["cycles"] = *cycles;
  else if (instructions) quota["instructions"] = *instructions;
  else if (scanlines) quota["scanlines"] = *scanlines;
  else quota["frames"] = frames.value_or(DEFAULT_RUN_FRAMES);
  quota["wait"] = true;

  const auto result = request("runtime.run", quota);
  json output = json::object();
  copyFields(result, output, {"stopped", "frames", "cycles", "instructions", "state"});
  output["cpu"] = cpuState(request);
  return formatToolResult(output);
}

McpToolResult stepTool(const ToolRequests& request, const McpParams& params) {
  const auto unit = params.enumOr("unit", {"instruction", "cycle", "scanline", "frame"}, "instruction");
  const auto count = params.optionalInteger("count", 1, 100'000).value_or(1);
  auto result = request("runtime.step", json{{"unit", unit}, {"count", count}});
  if (const auto pc = result.find("pc"); pc != result.end() && pc->is_number_integer()) *pc = dollarHex(pc->get<std::uint64_t>(), 4);
  result["cpu"] = cpuState(request);
  return formatToolResult(result);
}

McpToolResult breakpointTool(const ToolRequests& request, const McpParams& params) {
  const auto action = params.enumOr("action", {"add", "list", "remove", "clear", "enable", "disable", "update"}, "list");
  if (action == "add") {
    const auto kind = params.optionalEnum("kind", {"execute", "read", "write", "irq", "nmi", "brk", "reset"});
    if (!kind) throw shared::SchemaError("添加断点要给 kind：execute、read、write、irq、nmi、brk、reset");
    json body{{"kind", *kind}};
    if (const auto condition = params.optionalString("condition")) body["condition"] = *condition;
    // irq、nmi、brk、reset 是 CPU 响应中断或复位之后停下，没有地址。
    if (*kind == "execute" || *kind == "read" || *kind == "write") {
      const auto address = params.optionalAddress("address");
      if (!address) throw shared::SchemaError(*kind + " 断点要给 address");
      body["address"] = *address;
      if (const auto endAddress = params.optionalAddress("endAddress")) body["endAddress"] = *endAddress;
    }
    request("inspector.addBreakpoint", body);
  } else if (action == "remove") {
    const auto id = params.optionalInteger("id", 1);
    if (!id) throw shared::SchemaError("删除断点要给 id");
    request("inspector.removeBreakpoint", json{{"id", *id}});
  } else if (action == "clear") {
    request("inspector.clearBreakpoints");
  } else if (action == "enable" || action == "disable" || action == "update") {
    const auto id = params.optionalInteger("id", 1);
    if (!id) throw shared::SchemaError(action + " 要给 id");
    const auto condition = params.optionalString("condition");
    if (action == "update" && !condition) throw shared::SchemaError("update 要给 condition（空字符串表示去掉条件）");
    json body{{"id", *id}};
    if (action != "update") body["enabled"] = action == "enable";
    if (condition) body["condition"] = *condition;
    request("inspector.updateBreakpoint", body);
  }
  return formatToolResult(request("inspector.listBreakpoints"));
}

McpToolResult speedTool(const ToolRequests& request, const McpParams& params) {
  const auto percent = params.optionalInteger("percent", 10, 1000);
  const bool max = params.optionalBoolean("max", false);
  const auto audio = params.optionalEnum("audio", {"real", "fast"});
  if (!percent && !max && !audio) throw shared::SchemaError("要给 percent、max、audio 之一");
  if (percent && max) throw shared::SchemaError("percent 与 max 不能同时给");

  json result = json::object();
  if (percent || max) result.update(request("runtime.setSpeed", max ? json{{"max", true}} : json{{"percent", *percent}}));
  if (audio) result.update(request("output.setAudioMode", json{{"mode", *audio}}));
  return formatToolResult(result);
}

}  // namespace

std::vector<McpTool> buildRunTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_RUN, dispatch, runTool));
  tools.push_back(makeEmulatorTool(TOOL_STEP, dispatch, stepTool));
  tools.push_back(makeEmulatorTool(TOOL_BREAK, dispatch, breakpointTool));
  tools.push_back(makeEmulatorTool(TOOL_SPEED, dispatch, speedTool));
  return tools;
}

}  // namespace ember::infra::debug
