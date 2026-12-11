/*
 * ------------------------------------------------------------------------
 * 名称：mcp-tools-test.cpp
 * 说明：MCP 工具清单的测试：只有固定的 34 个模拟器工具，不开放按名字调用任意调试请求的通用工具；
 *       出错结果的格式。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "infra/debug/mcp/mcp-tools.hpp"

namespace {

using ember::platform::CancellationToken;
using nlohmann::json;

std::vector<ember::infra::debug::McpTool> buildTools() {
  return ember::infra::debug::buildMcpTools([](std::string_view, const json&, const CancellationToken&) -> json { return json::object(); });
}

TEST(McpTools, ProvidesOnlyTheFixedEmulatorTools) {
  const auto tools = buildTools();
  std::vector<std::string> names;
  for (const auto& tool : tools) {
    names.push_back(tool.name);
    EXPECT_FALSE(tool.description.empty());
    EXPECT_EQ(tool.inputSchema["type"], "object");
  }
  EXPECT_EQ(names, (std::vector<std::string>{"emu_run", "emu_step", "emu_break", "emu_speed", "emu_inspect", "emu_screen", "emu_input", "emu_record", "emu_profile", "emu_events", "emu_status", "emu_load", "emu_power", "emu_state", "emu_movie", "emu_floppy", "emu_tape",
                                             "emu_disk", "emu_rom", "emu_text", "emu_tiles", "emu_disasm", "emu_banks", "emu_compare",
                                             "emu_search", "emu_cheat", "emu_memory", "emu_access", "emu_eval", "emu_watch", "emu_ppu", "emu_audio", "emu_symbols", "emu_map"}));
}

TEST(McpTools, FailureResultHasOneTextAndIsMarkedAsError) {
  const auto result = ember::infra::debug::mcpFailure("坏了");
  EXPECT_TRUE(result.isError);
  ASSERT_EQ(result.content.size(), 1u);
  EXPECT_EQ(result.content[0].at("text"), "坏了");
}

}  // namespace
