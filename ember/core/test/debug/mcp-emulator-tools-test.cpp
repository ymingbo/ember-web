/*
 * ------------------------------------------------------------------------
 * 名称：mcp-emulator-tools-test.cpp
 * 说明：MCP 模拟器工具的测试：工具清单，以及 emu_run、emu_step、emu_break、emu_speed、emu_inspect、
 *       emu_screen、emu_input、emu_record、emu_profile、emu_events、emu_status、emu_load、emu_power、emu_state、
 *       emu_floppy、emu_tape
 *       发给核心的请求、参数检查与结果格式。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：用记录请求、按请求名回答的假分发函数，不启动核心。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace {

using ember::infra::debug::McpTool;
using ember::infra::debug::McpToolResult;
using ember::platform::CancellationToken;
using nlohmann::json;

/** 记录请求、按请求名回答的假核心与由它构建的工具。 */
struct Rig {
  Rig() {
    responses["inspector.getState"] = [](const json&) { return json::parse(R"({"states":[{"fields":[{"name":"pc","value":49152},{"name":"a","value":1}]}]})"); };
    responses["runtime.run"] = [](const json&) { return json::parse(R"({"stopped":"completed","frames":60,"cycles":1789,"state":"paused"})"); };
    responses["runtime.status"] = [](const json&) { return json{{"machine", "sb2000"}}; };
    tools = ember::infra::debug::buildEmulatorTools([this](std::string_view name, const json& params, const CancellationToken&) -> json {
      calls.emplace_back(std::string(name), params);
      const auto it = responses.find(std::string(name));
      return it == responses.end() ? json::object() : it->second(params);
    });
  }

  McpToolResult run(const std::string& name, const json& arguments) {
    for (const auto& tool : tools) {
      if (tool.name == name) return tool.call(arguments, CancellationToken());
    }
    ADD_FAILURE() << "没有工具 " << name;
    return {};
  }

  /** 已发出的请求名。 */
  [[nodiscard]] std::vector<std::string> names() const {
    std::vector<std::string> result;
    for (const auto& call : calls) result.push_back(call.first);
    return result;
  }

  /** 第一个叫这个名字的请求的参数。 */
  [[nodiscard]] json paramsOf(const std::string& name) const {
    for (const auto& call : calls) {
      if (call.first == name) return call.second;
    }
    ADD_FAILURE() << "没有发出请求 " << name;
    return json::object();
  }

  std::map<std::string, std::function<json(const json&)>> responses;
  std::vector<McpTool> tools;
  std::vector<std::pair<std::string, json>> calls;
};

std::string textOf(const McpToolResult& result, std::size_t index = 0) { return result.content.at(index).at("text").get<std::string>(); }

/** 结果文字开头的 JSON 部分：有 text 字段时它单独成块，跟在空行之后。 */
json jsonHeadOf(const McpToolResult& result) {
  const auto text = textOf(result);
  return json::parse(text.substr(0, text.find("\n\n")));
}

/** 结果文字里开头的 JSON 部分：有 text 字段时它单独成块，跟在空行之后。 */
json jsonPartOf(const McpToolResult& result) {
  const auto text = textOf(result);
  return json::parse(text.substr(0, text.find("\n\n")));
}

using Names = std::vector<std::string>;

TEST(McpEmulatorTools, ProvidesTheTwentySevenTools) {
  Rig rig;
  Names names;
  for (const auto& tool : rig.tools) {
    names.push_back(tool.name);
    EXPECT_FALSE(tool.description.empty()) << tool.name;
    EXPECT_EQ(tool.inputSchema["type"], "object") << tool.name;
  }
  EXPECT_EQ(names, (Names{"emu_run", "emu_step", "emu_break", "emu_speed", "emu_inspect", "emu_screen", "emu_input", "emu_record", "emu_profile", "emu_events", "emu_status", "emu_load", "emu_power", "emu_state", "emu_movie", "emu_floppy", "emu_tape",
                          "emu_disk", "emu_rom", "emu_text", "emu_tiles", "emu_disasm", "emu_banks", "emu_compare",
                          "emu_search", "emu_cheat", "emu_memory", "emu_access", "emu_eval", "emu_watch", "emu_ppu", "emu_audio", "emu_symbols", "emu_map"}));
}

TEST(McpEmulatorTools, RunWaitsForSixtyFramesByDefaultAndReportsTheCpu) {
  Rig rig;
  const auto result = rig.run("emu_run", json::object());
  EXPECT_FALSE(result.isError);
  EXPECT_EQ(rig.paramsOf("runtime.run"), (json{{"frames", 60}, {"wait", true}}));
  const auto output = json::parse(textOf(result));
  EXPECT_EQ(output["stopped"], "completed");
  EXPECT_EQ(output["cpu"]["pc"], "$C000");
  EXPECT_EQ(output["cpu"]["a"], 1);
}

TEST(McpEmulatorTools, RunTakesOneQuotaOnly) {
  Rig rig;
  static_cast<void>(rig.run("emu_run", {{"cycles", 500}}));
  EXPECT_EQ(rig.paramsOf("runtime.run"), (json{{"cycles", 500}, {"wait", true}}));
  EXPECT_THROW(static_cast<void>(rig.run("emu_run", {{"frames", 1}, {"cycles", 2}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_run", {{"frames", 0}})), ember::shared::SchemaError);
}

TEST(McpEmulatorTools, StepPassesTheUnitAndWritesThePcAsHex) {
  Rig rig;
  rig.responses["runtime.step"] = [](const json&) { return json{{"pc", 49153}, {"instructions", 1}}; };
  const auto output = json::parse(textOf(rig.run("emu_step", {{"unit", "scanline"}, {"count", 3}})));
  EXPECT_EQ(rig.paramsOf("runtime.step"), (json{{"unit", "scanline"}, {"count", 3}}));
  EXPECT_EQ(output["pc"], "$C001");
  EXPECT_EQ(output["cpu"]["pc"], "$C000");
  static_cast<void>(rig.run("emu_step", json::object()));
  EXPECT_THROW(static_cast<void>(rig.run("emu_step", {{"unit", "year"}})), ember::shared::SchemaError);
}

TEST(McpEmulatorTools, BreakAddsAddressAndEventBreakpoints) {
  Rig rig;
  rig.responses["inspector.listBreakpoints"] = [](const json&) { return json{{"breakpoints", json::array()}}; };
  static_cast<void>(rig.run("emu_break", {{"action", "add"}, {"kind", "execute"}, {"address", "$C000"}, {"endAddress", 49170}, {"condition", "a == 1"}}));
  EXPECT_EQ(rig.paramsOf("inspector.addBreakpoint"), (json{{"kind", "execute"}, {"address", 49152}, {"endAddress", 49170}, {"condition", "a == 1"}}));

  Rig events;
  static_cast<void>(events.run("emu_break", {{"action", "add"}, {"kind", "irq"}}));
  EXPECT_EQ(events.paramsOf("inspector.addBreakpoint"), (json{{"kind", "irq"}}));
  EXPECT_EQ(events.names().back(), "inspector.listBreakpoints");
}

TEST(McpEmulatorTools, BreakChecksItsParameters) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_break", {{"action", "add"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_break", {{"action", "add"}, {"kind", "write"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_break", {{"action", "remove"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_break", {{"action", "update"}, {"id", 1}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_break", {{"action", "add"}, {"kind", "execute"}, {"address", "xyz"}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
}

TEST(McpEmulatorTools, BreakUpdatesAndTogglesByIdWithoutLosingAnEmptyCondition) {
  Rig rig;
  static_cast<void>(rig.run("emu_break", {{"action", "update"}, {"id", 3}, {"condition", ""}}));
  EXPECT_EQ(rig.paramsOf("inspector.updateBreakpoint"), (json{{"id", 3}, {"condition", ""}}));
  Rig toggle;
  static_cast<void>(toggle.run("emu_break", {{"action", "disable"}, {"id", 3}}));
  EXPECT_EQ(toggle.paramsOf("inspector.updateBreakpoint"), (json{{"id", 3}, {"enabled", false}}));
}

TEST(McpEmulatorTools, SpeedNeedsOneSettingAndMergesTheResults) {
  Rig rig;
  rig.responses["runtime.setSpeed"] = [](const json&) { return json{{"speed", 200}}; };
  rig.responses["output.setAudioMode"] = [](const json&) { return json{{"mode", "fast"}}; };
  const auto output = json::parse(textOf(rig.run("emu_speed", {{"percent", 200}, {"audio", "fast"}})));
  EXPECT_EQ(rig.paramsOf("runtime.setSpeed"), (json{{"percent", 200}}));
  EXPECT_EQ(rig.paramsOf("output.setAudioMode"), (json{{"mode", "fast"}}));
  EXPECT_EQ(output, (json{{"speed", 200}, {"mode", "fast"}}));
  EXPECT_THROW(static_cast<void>(rig.run("emu_speed", json::object())), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_speed", {{"percent", 100}, {"max", true}})), ember::shared::SchemaError);
}

TEST(McpEmulatorTools, InspectMemoryReturnsAHexDump) {
  Rig rig;
  rig.responses["inspector.readMemory"] = [](const json&) { return json{{"length", 3}, {"data", json::binary(std::vector<std::uint8_t>{0x41, 0x00, 0xFF})}}; };
  const auto result = rig.run("emu_inspect", {{"what", "memory"}, {"address", "$C000"}, {"length", 3}});
  EXPECT_EQ(rig.paramsOf("inspector.readMemory"), (json{{"space", "cpu"}, {"address", 49152}, {"length", 3}}));
  ASSERT_EQ(result.content.size(), 1u);
  const auto text = textOf(result);
  // 文字字段单独成块：先是其余字段的 JSON，再是十六进制视图。
  EXPECT_NE(text.find("\"length\": 3"), std::string::npos) << text;
  EXPECT_NE(text.find("C000  41 00 FF" + std::string(40, ' ') + " |A..|"), std::string::npos) << text;
}

TEST(McpEmulatorTools, InspectWriteChecksTheBytes) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_inspect", {{"what", "write"}, {"address", 16}, {"bytes", json::array()}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_inspect", {{"what", "write"}, {"address", 16}, {"bytes", {256}}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
  static_cast<void>(rig.run("emu_inspect", {{"what", "write"}, {"address", 16}, {"bytes", {1, 2}}, {"space", "ppu"}}));
  EXPECT_EQ(rig.paramsOf("inspector.writeMemory"), (json{{"space", "ppu"}, {"address", 16}, {"bytes", {1, 2}}}));
}

TEST(McpEmulatorTools, InspectDisassemblesAndPrintsThePalette) {
  Rig rig;
  rig.responses["inspector.disassemble"] = [](const json&) {
    return json::parse(R"({"instructions":[{"address":49152,"bytes":"A9 01","text":"LDA #$01"},{"address":49154,"bytes":"02","text":"???","unofficial":true}]})");
  };
  rig.responses["inspector.getPalette"] = [](const json&) { return json{{"count", 2}, {"data", json::binary(std::vector<std::uint8_t>{0x12, 0x34, 0x56, 0xFF, 0xAB, 0xCD, 0xEF, 0xFF})}}; };

  const auto disassembly = textOf(rig.run("emu_inspect", {{"what", "disassemble"}, {"address", 49152}, {"count", 2}}));
  EXPECT_EQ(rig.paramsOf("inspector.disassemble"), (json{{"address", 49152}, {"count", 2}}));
  EXPECT_NE(disassembly.find("C000  A9 01     LDA #$01\nC002  02        ???  ; 非官方指令"), std::string::npos) << disassembly;

  const auto palette = textOf(rig.run("emu_inspect", {{"what", "palette"}}));
  EXPECT_NE(palette.find("00=#123456 01=#ABCDEF"), std::string::npos) << palette;
}

TEST(McpEmulatorTools, InspectRequiresWhatAndAnAddressWhereNeeded) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_inspect", json::object())), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_inspect", {{"what", "memory"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_inspect", {{"what", "resolve"}, {"address", 70000}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_inspect", {{"what", "setState"}})), ember::shared::SchemaError);
}

TEST(McpEmulatorTools, ScreenReturnsTheImageAndTheSizeAndSavesByName) {
  Rig rig;
  rig.responses["output.screenshot"] = [](const json& params) {
    json result{{"format", "png"}, {"width", 256}, {"height", 240}, {"byteLength", 3}};
    if (params.contains("file")) result["file"] = "C:/out/a.png";
    else result["data"] = json::binary(std::vector<std::uint8_t>{1, 2, 3});
    return result;
  };
  const auto plain = rig.run("emu_screen", json::object());
  ASSERT_EQ(plain.content.size(), 2u);
  EXPECT_EQ(plain.content[1]["type"], "image");
  EXPECT_EQ(plain.content[1]["mimeType"], "image/png");
  EXPECT_EQ(plain.content[1]["data"], "AQID");
  EXPECT_NE(textOf(plain).find("\"width\": 256"), std::string::npos);

  Rig saved;
  saved.responses = rig.responses;
  const auto withFile = saved.run("emu_screen", {{"file", "a.png"}, {"inline", false}});
  EXPECT_EQ(withFile.content.size(), 1u);
  EXPECT_EQ(saved.names(), (Names{"output.screenshot"}));
  EXPECT_EQ(saved.paramsOf("output.screenshot"), (json{{"format", "png"}, {"file", "a.png"}}));
  EXPECT_NE(textOf(withFile).find("C:/out/a.png"), std::string::npos);
}

/** 从请求记录里取出按键与运行的步骤，便于比较：“key KeyA down”“run 8”。 */
Names stepsOf(const Rig& rig) {
  Names steps;
  for (const auto& [name, params] : rig.calls) {
    if (name == "input.key") steps.push_back("key " + params["code"].get<std::string>() + (params["down"].get<bool>() ? " down" : " up"));
    else if (name == "runtime.run") steps.push_back("run " + std::to_string(params["frames"].get<int>()));
    else if (name == "input.pad") steps.push_back("pad " + std::to_string(params["buttons"].get<int>()));
  }
  return steps;
}

TEST(McpEmulatorTools, InputTextPressesShiftForCapitalsOnOrdinaryKeyboards) {
  Rig rig;
  const auto result = rig.run("emu_input", {{"kind", "key"}, {"text", "Aa"}, {"enter", true}});
  EXPECT_FALSE(result.isError);
  EXPECT_EQ(stepsOf(rig), (Names{"key ShiftLeft down", "key KeyA down", "run 8", "key KeyA up", "run 8", "key ShiftLeft up",  //
                                 "key KeyA down", "run 8", "key KeyA up", "run 8",                                            //
                                 "key Enter down", "run 8", "key Enter up", "run 8"}));
  EXPECT_EQ(jsonHeadOf(result)["keys"], 3);
}

TEST(McpEmulatorTools, InputTextReversesShiftOnUppercaseDefaultKeyboards) {
  Rig rig;
  rig.responses["runtime.status"] = [](const json&) { return json{{"machine", "pec9588"}}; };
  static_cast<void>(rig.run("emu_input", {{"kind", "key"}, {"text", "Aa"}, {"downFrames", 2}, {"upFrames", 3}}));
  EXPECT_EQ(stepsOf(rig), (Names{"key KeyA down", "run 2", "key KeyA up", "run 3",  //
                                 "key ShiftLeft down", "key KeyA down", "run 2", "key KeyA up", "run 3", "key ShiftLeft up"}));
}

TEST(McpEmulatorTools, InputTextWithAnUnsupportedCharacterTouchesNothing) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", {{"kind", "key"}, {"text", "ab\xC3\xA9"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", {{"kind", "key"}, {"text", "a"}, {"code", "KeyA"}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
}

TEST(McpEmulatorTools, InputTextMapsSymbolsToKeysAndIgnoresCarriageReturns) {
  Rig rig;
  static_cast<void>(rig.run("emu_input", {{"kind", "key"}, {"text", "!_:\".\t\r1"}}));
  Names pressed;
  int shifts = 0;
  for (const auto& step : stepsOf(rig)) {
    if (step == "key ShiftLeft down") ++shifts;
    else if (step.starts_with("key ") && step.ends_with(" down")) pressed.push_back(step.substr(4, step.size() - 9));
  }
  EXPECT_EQ(pressed, (Names{"Digit1", "Minus", "Semicolon", "Quote", "Period", "Tab", "Digit1"}));
  EXPECT_EQ(shifts, 4);
}

TEST(McpEmulatorTools, InputKeyActionsAndPad) {
  Rig rig;
  static_cast<void>(rig.run("emu_input", {{"kind", "key"}, {"code", "KeyQ"}, {"action", "down"}}));
  EXPECT_EQ(stepsOf(rig), (Names{"key KeyQ down"}));

  Rig pad;
  static_cast<void>(pad.run("emu_input", {{"kind", "pad"}, {"buttons", {"a", "Start"}}}));
  EXPECT_EQ(stepsOf(pad), (Names{"pad 9", "run 8", "pad 0", "run 4"}));
  Rig held;
  static_cast<void>(held.run("emu_input", {{"kind", "pad"}, {"buttons", 16}, {"hold", true}, {"port", 1}}));
  EXPECT_EQ(held.names(), (Names{"input.pad", "runtime.status"}));
  EXPECT_EQ(held.paramsOf("input.pad"), (json{{"port", 1}, {"buttons", 16}}));
  EXPECT_THROW(static_cast<void>(held.run("emu_input", {{"kind", "pad"}, {"buttons", {"fire"}}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(held.run("emu_input", {{"kind", "pad"}})), ember::shared::SchemaError);
}

const json PAD_RUN_AND_JUMP = json::parse(R"([{"buttons":["right","b"],"frames":30},{"buttons":["right","b","a"],"frames":18},{"buttons":["right"],"frames":20}])");

TEST(McpEmulatorTools, InputPadSequenceHoldsEachStepForItsFramesAndReleasesAtTheEnd) {
  Rig rig;
  const auto result = rig.run("emu_input", {{"kind", "pad"}, {"sequence", PAD_RUN_AND_JUMP}, {"port", 1}});
  EXPECT_EQ(stepsOf(rig), (Names{"pad 130", "run 30", "pad 131", "run 18", "pad 128", "run 20", "pad 0"}));
  EXPECT_EQ(rig.paramsOf("input.pad"), (json{{"port", 1}, {"buttons", 130}}));
  const auto head = jsonHeadOf(result);
  EXPECT_EQ(head["steps"], 3);
  EXPECT_EQ(head["frames"], 68);
  EXPECT_EQ(head["held"], false);

  Rig held;
  static_cast<void>(held.run("emu_input", {{"kind", "pad"}, {"sequence", PAD_RUN_AND_JUMP}, {"hold", true}}));
  EXPECT_EQ(stepsOf(held), (Names{"pad 130", "run 30", "pad 131", "run 18", "pad 128", "run 20"}));
}

TEST(McpEmulatorTools, InputPadSequenceReleasesTheButtonsWhenARunFails) {
  Rig rig;
  rig.responses["runtime.run"] = [](const json&) -> json { throw std::runtime_error("运行被中断"); };
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", {{"kind", "pad"}, {"sequence", PAD_RUN_AND_JUMP}})), std::runtime_error);
  EXPECT_EQ(stepsOf(rig), (Names{"pad 130", "run 30", "pad 0"}));
}

TEST(McpEmulatorTools, InputPadSequenceIsCheckedBeforeTouchingTheMachine) {
  Rig rig;
  const auto sequenceOf = [](const char* text) { return json{{"kind", "pad"}, {"sequence", json::parse(text)}}; };
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", {{"kind", "pad"}, {"sequence", PAD_RUN_AND_JUMP}, {"buttons", 1}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", sequenceOf("[]"))), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", sequenceOf(R"([{"buttons":["a"],"frames":1},{"buttons":["a"],"frames":0}])"))), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", sequenceOf(R"([{"buttons":["a"]}])"))), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", sequenceOf(R"([{"frames":5}])"))), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", sequenceOf(R"([{"buttons":["fire"],"frames":5}])"))), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", sequenceOf(R"([{"buttons":["a"],"frames":5,"extra":1}])"))), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", {{"kind", "pad"}, {"sequence", 5}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
}

TEST(McpEmulatorTools, InputFamilyKeyboardAndReleaseAll) {
  Rig rig;
  static_cast<void>(rig.run("emu_input", {{"kind", "familyKeyboard"}}));
  EXPECT_EQ(rig.paramsOf("input.setFamilyKeyboard"), (json{{"connected", true}}));
  static_cast<void>(rig.run("emu_input", {{"kind", "releaseAll"}}));
  EXPECT_EQ(rig.names().back(), "runtime.status");
  EXPECT_NE(std::find(rig.names().begin(), rig.names().end(), "input.releaseAll"), rig.names().end());
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", json::object())), ember::shared::SchemaError);
}

TEST(McpEmulatorTools, InputHasNoMouse) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_input", {{"kind", "mouse"}, {"event", "move"}, {"dx", 3}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
  for (const auto& tool : rig.tools) {
    if (tool.name != "emu_input") continue;
    const auto kinds = tool.inputSchema["properties"]["kind"]["enum"];
    EXPECT_EQ(std::find(kinds.begin(), kinds.end(), "mouse"), kinds.end());
    EXPECT_FALSE(tool.inputSchema["properties"].contains("event"));
  }
}

TEST(McpEmulatorTools, EveryInputResultCarriesTheRunMode) {
  Rig rig;
  rig.responses["runtime.status"] = [](const json&) { return json{{"machine", "fc"}, {"mode", "paused"}}; };
  for (const json& arguments : {json{{"kind", "key"}, {"code", "KeyA"}}, json{{"kind", "key"}, {"text", "a"}}, json{{"kind", "pad"}, {"buttons", 1}}, json{{"kind", "pad"}, {"buttons", 1}, {"hold", true}}, json{{"kind", "pad"}, {"sequence", PAD_RUN_AND_JUMP}}, json{{"kind", "familyKeyboard"}}, json{{"kind", "releaseAll"}}}) {
    EXPECT_EQ(jsonHeadOf(rig.run("emu_input", arguments))["mode"], "paused") << arguments.dump();
  }
}

TEST(McpEmulatorTools, RecordRemembersTheIdsOfTheRunningRecords) {
  Rig rig;
  rig.responses["inspector.traceStart"] = [](const json&) { return json{{"id", 7}}; };
  rig.responses["inspector.traceRead"] = [](const json&) { return json{{"first", 0}, {"total", 2}, {"lines", {"a", "b"}}}; };
  rig.responses["inspector.traceStop"] = [](const json&) { return json{{"file", "C:/out/trace-7.txt"}, {"lines", 2}, {"truncated", false}}; };

  const auto started = json::parse(textOf(rig.run("emu_record", {{"action", "start"}, {"kind", "instruction"}, {"ring", true}, {"maxLines", 500}})));
  EXPECT_EQ(started, (json{{"kind", "instruction"}, {"id", 7}, {"started", true}}));
  EXPECT_EQ(rig.paramsOf("inspector.traceStart"), (json{{"kind", "instruction"}, {"ring", true}, {"maxLines", 500}}));

  const auto read = json::parse(textOf(rig.run("emu_record", {{"action", "read"}, {"kind", "instruction"}, {"from", 1}})));
  EXPECT_EQ(rig.paramsOf("inspector.traceRead"), (json{{"id", 7}, {"from", 1}}));
  EXPECT_EQ(read["total"], 2);

  const auto stopped = json::parse(textOf(rig.run("emu_record", {{"action", "stop"}, {"kind", "instruction"}})));
  EXPECT_EQ(stopped["file"], "C:/out/trace-7.txt");
  // 结束后记录被忘掉，再不给 id 就无从找起。
  EXPECT_THROW(static_cast<void>(rig.run("emu_record", {{"action", "stop"}, {"kind", "instruction"}})), ember::shared::SchemaError);
}

TEST(McpEmulatorTools, RecordNeedsAnIdWhenSeveralRecordsRun) {
  Rig rig;
  int next = 0;
  rig.responses["inspector.traceStart"] = [&next](const json&) { return json{{"id", ++next}}; };
  static_cast<void>(rig.run("emu_record", {{"action", "start"}, {"kind", "io"}}));
  static_cast<void>(rig.run("emu_record", {{"action", "start"}, {"kind", "io"}}));
  EXPECT_THROW(static_cast<void>(rig.run("emu_record", {{"action", "read"}, {"kind", "io"}})), ember::shared::SchemaError);
  static_cast<void>(rig.run("emu_record", {{"action", "read"}, {"kind", "io"}, {"id", 2}}));
  EXPECT_EQ(rig.paramsOf("inspector.traceRead"), (json{{"id", 2}}));
}

TEST(McpEmulatorTools, RecordCallLogAndCdl) {
  Rig rig;
  rig.responses["inspector.callLogStart"] = [](const json&) { return json{{"id", 4}}; };
  rig.responses["inspector.callLogStop"] = [](const json&) { return json{{"file", "C:/out/calllog-4.txt"}, {"lines", 9}, {"truncated", false}}; };
  rig.responses["inspector.cdlStart"] = [](const json&) { return json{{"size", 32768}}; };
  rig.responses["inspector.cdlStop"] = [](const json&) { return json{{"codeBytes", 100}, {"dataBytes", 20}}; };
  rig.responses["inspector.cdlSave"] = [](const json&) { return json{{"file", "C:/out/prg.cdl"}, {"size", 32768}}; };

  EXPECT_THROW(static_cast<void>(rig.run("emu_record", {{"action", "start"}, {"kind", "callLog"}})), ember::shared::SchemaError);
  static_cast<void>(rig.run("emu_record", {{"action", "start"}, {"kind", "callLog"}, {"address", "$C100"}, {"stackBytes", 2}}));
  EXPECT_EQ(rig.paramsOf("inspector.callLogStart"), (json{{"address", 49408}, {"stackBytes", 2}}));
  static_cast<void>(rig.run("emu_record", {{"action", "stop"}, {"kind", "callLog"}}));
  EXPECT_EQ(rig.paramsOf("inspector.callLogStop"), (json{{"id", 4}}));

  EXPECT_THROW(static_cast<void>(rig.run("emu_record", {{"action", "read"}, {"kind", "cdl"}})), ember::shared::SchemaError);
  EXPECT_EQ(json::parse(textOf(rig.run("emu_record", {{"action", "start"}, {"kind", "cdl"}}))), (json{{"kind", "cdl"}, {"started", true}, {"size", 32768}}));
  EXPECT_EQ(json::parse(textOf(rig.run("emu_record", {{"action", "stop"}, {"kind", "cdl"}}))), (json{{"kind", "cdl"}, {"stopped", true}, {"file", "C:/out/prg.cdl"}, {"size", 32768}, {"codeBytes", 100}, {"dataBytes", 20}}));
}

TEST(McpEmulatorTools, ProfileWritesAddressesAsHexAndTheEntriesAsText) {
  Rig rig;
  rig.responses["inspector.profilerGet"] = [](const json&) {
    return json::parse(R"({"active":true,"totalCycles":300,"entries":[
      {"kind":"root","address":0,"calls":1,"inclusiveCycles":300,"exclusiveCycles":100},
      {"kind":"jsr","address":49152,"calls":4,"inclusiveCycles":200,"exclusiveCycles":200}]})");
  };
  const auto result = rig.run("emu_profile", json::object());
  const auto output = jsonPartOf(result);
  EXPECT_FALSE(output["entries"][0].contains("address"));
  EXPECT_EQ(output["entries"][1]["address"], "$C000");
  const auto text = textOf(result, 0);
  EXPECT_NE(text.find("root  调用 1 次  含子程序 300 周期  不含子程序 100 周期\njsr $C000  调用 4 次  含子程序 200 周期  不含子程序 200 周期"), std::string::npos) << text;

  Rig start;
  EXPECT_EQ(json::parse(textOf(start.run("emu_profile", {{"action", "start"}}))), (json{{"action", "start"}, {"started", true}}));
}

TEST(McpEmulatorTools, EventsStartGetAndStop) {
  Rig rig;
  rig.responses["inspector.eventsGet"] = [](const json&) {
    return json::parse(R"({"active":true,"frame":5,"dropped":0,"events":[
      {"kind":"write","frame":4,"scanline":10,"dot":20,"address":8192,"value":128,"pc":49152,"cycles":99},
      {"kind":"nmi","frame":4,"scanline":241,"dot":1,"address":50000,"pc":49200,"cycles":120}]})");
  };
  static_cast<void>(rig.run("emu_events", {{"action", "start"}, {"maxEvents", 1000}}));
  EXPECT_EQ(rig.paramsOf("inspector.eventsStart"), (json{{"maxEvents", 1000}}));

  const auto result = rig.run("emu_events", {{"fromFrame", 4}});
  EXPECT_EQ(rig.paramsOf("inspector.eventsGet"), (json{{"fromFrame", 4}}));
  const auto text = textOf(result);
  EXPECT_NE(text.find("帧 4 行 10 点 20  write $2000=$80 指令 $C000  周期 99\n帧 4 行 241 点 1  nmi 处理程序 $C350 返回 $C030  周期 120"), std::string::npos) << text;
  EXPECT_NE(text.find("\"count\": 2"), std::string::npos) << text;

  static_cast<void>(rig.run("emu_events", {{"action", "stop"}}));
  EXPECT_EQ(rig.names().back(), "inspector.eventsStop");
}

TEST(McpEmulatorTools, LongResultsAreCutWithoutSplittingCharacters) {
  const auto result = ember::infra::debug::formatToolResult(json{{"text", std::string(30000, 'x') + "中文"}});
  const auto text = textOf(result);
  EXPECT_NE(text.find("已截断"), std::string::npos);
  EXPECT_LT(text.size(), 21000u);
}

TEST(McpEmulatorTools, StatusReturnsTheRuntimeStatus) {
  Rig rig;
  EXPECT_EQ(json::parse(textOf(rig.run("emu_status", json::object()))), (json{{"machine", "sb2000"}}));
  EXPECT_EQ(rig.names(), (Names{"runtime.status"}));
}

TEST(McpEmulatorTools, LoadPutsACartridgeInPausedAndReturnsTheStatus) {
  Rig rig;
  const auto result = rig.run("emu_load", {{"file", "C:/roms/game.nes"}, {"diskImage", "C:/disks/a.img"}});
  EXPECT_EQ(rig.names(), (Names{"cartridges.load", "media.floppyInsert", "runtime.status"}));
  EXPECT_EQ(rig.paramsOf("cartridges.load"), (json{{"path", "C:/roms/game.nes"}, {"powerOn", true}, {"resume", false}}));
  EXPECT_EQ(rig.paramsOf("media.floppyInsert"), (json{{"drive", 0}, {"path", "C:/disks/a.img"}}));
  EXPECT_EQ(json::parse(textOf(result)), (json{{"machine", "sb2000"}}));

  Rig off;
  static_cast<void>(off.run("emu_load", {{"file", "a.nes"}, {"powerOn", false}, {"familyKeyboard", true}}));
  EXPECT_EQ(off.names(), (Names{"input.setFamilyKeyboard", "cartridges.load", "runtime.status"}));
  EXPECT_EQ(off.paramsOf("input.setFamilyKeyboard"), (json{{"connected", true}}));
  EXPECT_EQ(off.paramsOf("cartridges.load")["powerOn"], false);
}

TEST(McpEmulatorTools, LoadBootsAMachineWithTheChosenRomOrTheStoredOne) {
  Rig stored;
  static_cast<void>(stored.run("emu_load", {{"machine", "yuxing98"}}));
  EXPECT_EQ(stored.names(), (Names{"machines.boot", "runtime.status"}));
  EXPECT_EQ(stored.paramsOf("machines.boot"), (json{{"machine", "yuxing98"}, {"powerOn", true}, {"resume", false}}));

  Rig chosen;
  static_cast<void>(chosen.run("emu_load", {{"machine", "sb2000"}, {"firmware", "C:/bios.rom"}}));
  EXPECT_EQ(chosen.names(), (Names{"machines.bootWithRom", "runtime.status"}));
  EXPECT_EQ(chosen.paramsOf("machines.bootWithRom"), (json{{"machine", "sb2000"}, {"path", "C:/bios.rom"}, {"powerOn", true}, {"resume", false}}));
}

TEST(McpEmulatorTools, LoadPreviewOnlyParsesTheHeader) {
  Rig rig;
  rig.responses["cartridges.parseHeader"] = [](const json&) { return json{{"header", {{"mapper", 4}}}}; };
  const auto result = rig.run("emu_load", {{"file", "a.nes"}, {"preview", true}});
  EXPECT_EQ(rig.names(), (Names{"cartridges.parseHeader"}));
  EXPECT_EQ(rig.paramsOf("cartridges.parseHeader"), (json{{"path", "a.nes"}}));
  EXPECT_EQ(json::parse(textOf(result))["header"]["mapper"], 4);
}

TEST(McpEmulatorTools, LoadChecksTheParameterCombination) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_load", json::object())), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_load", {{"file", "a.nes"}, {"machine", "sb2000"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_load", {{"file", "a.nes"}, {"firmware", "b.rom"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_load", {{"preview", true}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_load", {{"preview", true}, {"machine", "sb2000"}, {"file", "a.nes"}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
}

TEST(McpEmulatorTools, PowerOnKeepsPausedOffPowersDownAndBothReturnTheStatus) {
  Rig rig;
  rig.responses["runtime.status"] = [](const json&) { return json{{"power", "on"}, {"mode", "paused"}}; };
  const auto on = rig.run("emu_power", {{"action", "on"}});
  EXPECT_EQ(rig.paramsOf("runtime.powerOn"), (json{{"resume", false}}));
  EXPECT_EQ(json::parse(textOf(on))["mode"], "paused");
  static_cast<void>(rig.run("emu_power", {{"action", "off"}}));
  EXPECT_EQ(rig.names(), (Names{"runtime.powerOn", "runtime.status", "runtime.powerOff", "runtime.status"}));
}

TEST(McpEmulatorTools, PowerResetPassesTheKindAndHoldKeysOfASoftReset) {
  Rig rig;
  static_cast<void>(rig.run("emu_power", {{"action", "reset"}, {"kind", "soft"}, {"holdKeys", {"F8", "ControlLeft"}}}));
  EXPECT_EQ(rig.paramsOf("runtime.reset"), (json{{"kind", "soft"}, {"holdKeys", {"F8", "ControlLeft"}}}));
  Rig hard;
  static_cast<void>(hard.run("emu_power", {{"action", "reset"}, {"kind", "hard"}}));
  EXPECT_EQ(hard.paramsOf("runtime.reset"), (json{{"kind", "hard"}}));
}

TEST(McpEmulatorTools, PowerChecksItsParameters) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_power", json::object())), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_power", {{"action", "reset"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_power", {{"action", "reset"}, {"kind", "hard"}, {"holdKeys", {"F8"}}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_power", {{"action", "on"}, {"kind", "soft"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_power", {{"action", "restart"}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
}

TEST(McpEmulatorTools, StateSavesAndLoadsByName) {
  Rig rig;
  static_cast<void>(rig.run("emu_state", {{"action", "save"}, {"name", "boss"}}));
  EXPECT_EQ(rig.paramsOf("runtime.saveState"), (json{{"name", "boss"}}));
  static_cast<void>(rig.run("emu_state", {{"action", "load"}, {"name", "boss"}}));
  EXPECT_EQ(rig.paramsOf("runtime.loadState"), (json{{"name", "boss"}}));
  EXPECT_EQ(rig.names().back(), "runtime.status");
  EXPECT_THROW(static_cast<void>(rig.run("emu_state", {{"action", "save"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_state", {{"action", "save"}, {"name", std::string(65, 'a')}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_state", {{"name", "boss"}})), ember::shared::SchemaError);
}

TEST(McpEmulatorTools, FloppyListsByDefaultAndUsesDriveZeroUnlessTold) {
  Rig rig;
  rig.responses["media.floppyStatus"] = [](const json&) { return json{{"drives", json::array()}}; };
  static_cast<void>(rig.run("emu_floppy", json::object()));
  EXPECT_EQ(rig.names(), (Names{"media.floppyStatus"}));

  Rig insert;
  static_cast<void>(insert.run("emu_floppy", {{"action", "insert"}, {"path", "D:/a.img"}}));
  EXPECT_EQ(insert.paramsOf("media.floppyInsert"), (json{{"drive", 0}, {"path", "D:/a.img"}, {"writeProtected", false}}));
  static_cast<void>(insert.run("emu_floppy", {{"action", "insert"}, {"path", "D:/b.img"}, {"drive", 1}, {"writeProtected", true}}));
  EXPECT_EQ(insert.calls.back().second, (json{{"drive", 1}, {"path", "D:/b.img"}, {"writeProtected", true}}));
}

TEST(McpEmulatorTools, FloppyEjectSaveAndWriteProtect) {
  Rig rig;
  static_cast<void>(rig.run("emu_floppy", {{"action", "eject"}, {"drive", 1}}));
  EXPECT_EQ(rig.paramsOf("media.floppyEject"), (json{{"drive", 1}}));
  static_cast<void>(rig.run("emu_floppy", {{"action", "save"}}));
  EXPECT_EQ(rig.paramsOf("media.floppySave"), (json{{"drive", 0}}));
  static_cast<void>(rig.run("emu_floppy", {{"action", "writeProtect"}, {"writeProtected", true}}));
  EXPECT_EQ(rig.paramsOf("media.floppyWriteProtect"), (json{{"drive", 0}, {"writeProtected", true}}));
}

TEST(McpEmulatorTools, FloppyChecksItsParameters) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_floppy", {{"action", "insert"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_floppy", {{"action", "writeProtect"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_floppy", {{"action", "eject"}, {"drive", 4}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_floppy", {{"action", "format"}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
}

TEST(McpEmulatorTools, TapeActionsMapToTheTapeRequests) {
  Rig rig;
  static_cast<void>(rig.run("emu_tape", {{"action", "load"}, {"path", "D:/a.wav"}}));
  EXPECT_EQ(rig.paramsOf("media.tapeLoad"), (json{{"path", "D:/a.wav"}}));
  static_cast<void>(rig.run("emu_tape", {{"action", "record"}, {"path", "D:/r.wav"}}));
  EXPECT_EQ(rig.paramsOf("media.tapeRecord"), (json{{"path", "D:/r.wav"}}));
  static_cast<void>(rig.run("emu_tape", {{"action", "seek"}, {"position", 12.5}}));
  EXPECT_EQ(rig.paramsOf("media.tapeSeek"), (json{{"position", 12.5}}));
  for (const char* action : {"play", "stop", "eject"}) static_cast<void>(rig.run("emu_tape", {{"action", action}}));
  static_cast<void>(rig.run("emu_tape", json::object()));
  const auto names = rig.names();
  EXPECT_EQ(Names(names.begin() + 3, names.end()), (Names{"media.tapePlay", "media.tapeStop", "media.tapeEject", "media.tapeStatus"}));
}

TEST(McpEmulatorTools, TapeChecksItsParameters) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_tape", {{"action", "load"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_tape", {{"action", "seek"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_tape", {{"action", "seek"}, {"position", -1}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_tape", {{"action", "rewind"}})), ember::shared::SchemaError);
  EXPECT_TRUE(rig.calls.empty());
}

}  // namespace
