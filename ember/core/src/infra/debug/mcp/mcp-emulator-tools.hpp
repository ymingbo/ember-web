/*
 * ------------------------------------------------------------------------
 * 名称：mcp-emulator-tools.hpp
 * 说明：MCP 上的模拟器工具：emu_run、emu_step、emu_break、emu_speed、emu_inspect、emu_screen、
 *       emu_input、emu_record、emu_profile、emu_events、emu_status、emu_load、emu_power、emu_state、
 *       emu_movie、emu_floppy、emu_tape、emu_disk、emu_rom、
 *       emu_text、emu_tiles、emu_disasm、emu_banks、
 *       emu_compare、emu_search、emu_cheat、emu_memory、emu_access、emu_eval、
 *       emu_watch、emu_ppu、emu_audio、emu_symbols、emu_map，以及它们共用的请求调用与结果整理。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：工具由核心的调试请求组合而成，经 Dispatcher 调用，与 WebSocket 连接共用同一套请求；工具的
 *       名字、说明与参数见 mcp-emulator-definitions.* 与 mcp-research-definitions.cpp，实现在
 *       mcp-run-tools.cpp、mcp-inspect-tools.cpp、mcp-input-tools.cpp、mcp-record-tools.cpp、
 *       mcp-load-tools.cpp、mcp-machine-tools.cpp、mcp-media-tools.cpp、mcp-search-tools.cpp、
 *       mcp-analysis-tools.cpp、mcp-graphics-tools.cpp 与 mcp-symbol-tools.cpp。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "infra/debug/mcp/mcp-emulator-definitions.hpp"
#include "infra/debug/mcp/mcp-params.hpp"
#include "infra/debug/mcp/mcp-tools.hpp"

namespace ember::infra::debug {

/** 工具里向核心发请求的函数：绑定了分发函数与这次调用的取消令牌。 */
class ToolRequests {
 public:
  ToolRequests(const Dispatcher& dispatch, const platform::CancellationToken& cancel) : dispatch_(dispatch), cancel_(cancel) {}

  /** 发一个请求，返回结果；核心报错时抛出 CoreError。只要效果的请求可以不用结果。 */
  nlohmann::json operator()(std::string_view method, const nlohmann::json& params = nlohmann::json::object()) const { return dispatch_(method, params, cancel_); }

 private:
  const Dispatcher& dispatch_;
  const platform::CancellationToken& cancel_;
};

/** 一个工具的处理函数：请求函数与参数进，结果出。 */
using ToolHandler = std::function<McpToolResult(const ToolRequests& request, const McpParams& params)>;

/** 按定义创建工具：参数不是对象之外的检查由处理函数负责。 */
[[nodiscard]] McpTool makeEmulatorTool(const McpToolDefinition& definition, const Dispatcher& dispatch, ToolHandler handler);

/** 把整数写成固定位数的大写十六进制。 */
[[nodiscard]] std::string hexText(std::uint64_t value, int digits);

/** 把整数写成 $ 开头的大写十六进制，如 $C000。 */
[[nodiscard]] std::string dollarHex(std::uint64_t value, int digits);

/** CPU 的状态：每个状态项一个字段，pc 写成 $ 开头的十六进制。 */
[[nodiscard]] nlohmann::json cpuState(const ToolRequests& request);

/**
 * 把请求的结果整理成工具结果：结果里的 text 与 listing 字段单独成块原样输出，其余字段写成缩进
 * 的 JSON；超过 20000 个字符时截断并说明。
 */
[[nodiscard]] McpToolResult formatToolResult(const nlohmann::json& result);

/** 结果里的二进制字段 data；没有时是空。 */
[[nodiscard]] std::vector<std::uint8_t> binaryData(const nlohmann::json& result);

/**
 * 解析十六进制字节序列：字节之间用空格、逗号或换行分开，每个字节 1 到 2 位，可带 0x 或 $ 前缀。
 * @throws shared::SchemaError 格式不对。
 */
[[nodiscard]] std::vector<std::int64_t> parseHexBytes(const std::string& text);

/** 运行、单步、断点与速度：emu_run、emu_step、emu_break、emu_speed。 */
[[nodiscard]] std::vector<McpTool> buildRunTools(const Dispatcher& dispatch);

/** 检查与截图：emu_inspect、emu_screen。 */
[[nodiscard]] std::vector<McpTool> buildInspectTools(const Dispatcher& dispatch);

/** 输入：emu_input。 */
[[nodiscard]] std::vector<McpTool> buildInputTools(const Dispatcher& dispatch);

/** 记录与分析：emu_record、emu_profile、emu_events。 */
[[nodiscard]] std::vector<McpTool> buildRecordTools(const Dispatcher& dispatch);

/** 状态与载入：emu_status、emu_load。 */
[[nodiscard]] std::vector<McpTool> buildLoadTools(const Dispatcher& dispatch);

/** 电源、复位与存档：emu_power、emu_state。 */
[[nodiscard]] std::vector<McpTool> buildMachineTools(const Dispatcher& dispatch);

/** emu_disk。 */
[[nodiscard]] std::vector<McpTool> buildDiskTools(const Dispatcher& dispatch);

/** emu_rom。 */
[[nodiscard]] std::vector<McpTool> buildRomTools(const Dispatcher& dispatch);

/** emu_text。 */
[[nodiscard]] std::vector<McpTool> buildTextTools(const Dispatcher& dispatch);

/** emu_tiles。 */
[[nodiscard]] std::vector<McpTool> buildTileTools(const Dispatcher& dispatch);

/** emu_disasm、emu_banks。 */
[[nodiscard]] std::vector<McpTool> buildDisasmTools(const Dispatcher& dispatch);

/** emu_compare。 */
[[nodiscard]] std::vector<McpTool> buildCompareTools(const Dispatcher& dispatch);

/** 软驱与磁带：emu_floppy、emu_tape。 */
[[nodiscard]] std::vector<McpTool> buildMediaTools(const Dispatcher& dispatch);

/** 内存研究：emu_search、emu_cheat、emu_memory。 */
[[nodiscard]] std::vector<McpTool> buildSearchTools(const Dispatcher& dispatch);

/** 表达式与访问记录：emu_access、emu_eval、emu_watch。 */
[[nodiscard]] std::vector<McpTool> buildAnalysisTools(const Dispatcher& dispatch);

/** 图形与声音：emu_ppu、emu_audio。 */
[[nodiscard]] std::vector<McpTool> buildGraphicsTools(const Dispatcher& dispatch);

/** 符号与地址映射：emu_symbols、emu_map。 */
[[nodiscard]] std::vector<McpTool> buildSymbolTools(const Dispatcher& dispatch);

/** 全部模拟器工具。 */
[[nodiscard]] std::vector<McpTool> buildEmulatorTools(const Dispatcher& dispatch);

}  // namespace ember::infra::debug
