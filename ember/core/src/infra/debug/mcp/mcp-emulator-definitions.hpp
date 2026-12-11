/*
 * ------------------------------------------------------------------------
 * 名称：mcp-emulator-definitions.hpp
 * 说明：MCP 模拟器工具的定义：工具名、给模型看的说明与参数的 JSON Schema。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：手写，不由 Schema 生成；工具的实现在同目录的 mcp-*-tools.cpp。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string_view>

namespace ember::infra::debug {

/** 一个工具的定义。 */
struct McpToolDefinition {
  std::string_view name;
  std::string_view description;
  /** 参数的 JSON Schema 文字，根是 object。 */
  std::string_view inputSchema;
};

/** emu_run。 */
extern const McpToolDefinition TOOL_RUN;

/** emu_step。 */
extern const McpToolDefinition TOOL_STEP;

/** emu_break。 */
extern const McpToolDefinition TOOL_BREAK;

/** emu_inspect。 */
extern const McpToolDefinition TOOL_INSPECT;

/** emu_screen。 */
extern const McpToolDefinition TOOL_SCREEN;

/** emu_input。 */
extern const McpToolDefinition TOOL_INPUT;

/** emu_record。 */
extern const McpToolDefinition TOOL_RECORD;

/** emu_profile。 */
extern const McpToolDefinition TOOL_PROFILE;

/** emu_events。 */
extern const McpToolDefinition TOOL_EVENTS;

/** emu_speed。 */
extern const McpToolDefinition TOOL_SPEED;

/** emu_status。 */
extern const McpToolDefinition TOOL_STATUS;

/** emu_load。 */
extern const McpToolDefinition TOOL_LOAD;

/** emu_power。 */
extern const McpToolDefinition TOOL_POWER;

/** emu_state。 */
extern const McpToolDefinition TOOL_STATE;

/** emu_floppy。 */
extern const McpToolDefinition TOOL_FLOPPY;

/** emu_tape。 */
extern const McpToolDefinition TOOL_TAPE;

/** emu_search。 */
extern const McpToolDefinition TOOL_SEARCH;

/** emu_cheat。 */
extern const McpToolDefinition TOOL_CHEAT;

/** emu_memory。 */
extern const McpToolDefinition TOOL_MEMORY;

/** emu_access。 */
extern const McpToolDefinition TOOL_ACCESS;

/** emu_eval。 */
extern const McpToolDefinition TOOL_EVAL;

/** emu_watch。 */
extern const McpToolDefinition TOOL_WATCH;

/** emu_ppu。 */
extern const McpToolDefinition TOOL_PPU;

/** emu_audio。 */
extern const McpToolDefinition TOOL_AUDIO;

/** emu_symbols。 */
extern const McpToolDefinition TOOL_SYMBOLS;

/** emu_map。 */
extern const McpToolDefinition TOOL_MAP;

/** emu_movie。 */
extern const McpToolDefinition TOOL_MOVIE;

/** emu_disk。 */
extern const McpToolDefinition TOOL_DISK;

/** emu_rom。 */
extern const McpToolDefinition TOOL_ROM;

/** emu_text。 */
extern const McpToolDefinition TOOL_TEXT;

/** emu_tiles。 */
extern const McpToolDefinition TOOL_TILES;

/** emu_disasm。 */
extern const McpToolDefinition TOOL_DISASM;

/** emu_banks。 */
extern const McpToolDefinition TOOL_BANKS;

/** emu_compare。 */
extern const McpToolDefinition TOOL_COMPARE;

}  // namespace ember::infra::debug
