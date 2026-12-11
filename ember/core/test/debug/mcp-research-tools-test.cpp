/*
 * ------------------------------------------------------------------------
 * 名称：mcp-research-tools-test.cpp
 * 说明：MCP 研究类模拟器工具的测试：emu_search、
 *       emu_cheat、emu_memory、emu_access、emu_eval、emu_watch、
 *       emu_ppu、emu_audio、emu_symbols、emu_map、emu_movie，以及 emu_state 的文件操作，
 *       发给核心的请求、参数检查与结果格式。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：用记录请求、按请求名回答的假分发函数，不启动核心。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <functional>
#include <map>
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
    responses["runtime.status"] = [](const json&) { return json{{"machine", "fc"}}; };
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

  /** 第一个叫这个名字的请求的参数。 */
  [[nodiscard]] json paramsOf(const std::string& name) const {
    for (const auto& call : calls) {
      if (call.first == name) return call.second;
    }
    ADD_FAILURE() << "没有发出请求 " << name;
    return json::object();
  }

  /** 叫这个名字的请求的个数。 */
  [[nodiscard]] std::size_t countOf(const std::string& name) const {
    std::size_t count = 0;
    for (const auto& call : calls) count += call.first == name ? 1 : 0;
    return count;
  }

  std::map<std::string, std::function<json(const json&)>> responses;
  std::vector<McpTool> tools;
  std::vector<std::pair<std::string, json>> calls;
};

std::string textOf(const McpToolResult& result, std::size_t index = 0) { return result.content.at(index).at("text").get<std::string>(); }

/** 结果文字开头的 JSON 部分：有 text 字段时它单独成块，跟在空行之后。 */
json jsonPartOf(const McpToolResult& result) {
  const auto text = textOf(result);
  return json::parse(text.substr(0, text.find("\n\n")));
}

/** 结果文字里跟在 JSON 之后的文字块。 */
std::string trailingTextOf(const McpToolResult& result) {
  const auto text = textOf(result);
  const auto at = text.find("\n\n");
  return at == std::string::npos ? std::string() : text.substr(at + 2);
}

/** 一段二进制数据，放在结果的 data 字段里。 */
json binaryResult(const std::vector<std::uint8_t>& bytes, json base = json::object()) {
  base["data"] = json::binary(bytes);
  return base;
}

TEST(McpSearchTool, StartSendsOnlyTheGivenFieldsAndReportsTheSearch) {
  Rig rig;
  rig.responses["inspector.searchStart"] = [](const json&) { return json{{"search", {{"id", 3}, {"space", "cpu"}, {"count", 2048}}}}; };
  const auto result = rig.run("emu_search", {{"action", "start"}, {"address", 0}, {"length", 2048}, {"compare", "equal"}, {"value", 5}});
  EXPECT_EQ(rig.paramsOf("inspector.searchStart"), (json{{"space", "cpu"}, {"address", 0}, {"length", 2048}, {"compare", "equal"}, {"value", 5}}));
  const auto output = jsonPartOf(result);
  EXPECT_EQ(output["search"]["id"], 3);
  EXPECT_EQ(output["search"]["count"], 2048);
}

TEST(McpSearchTool, FilterAndListNeedTheSearchIdAndFilterNeedsACompare) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_search", {{"action", "filter"}, {"compare", "changed"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_search", {{"action", "list"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_search", {{"action", "filter"}, {"id", 1}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_search", {{"action", "dig"}})), ember::shared::SchemaError);
}

TEST(McpSearchTool, ListWritesEachMatchAsALineWithAddressValueAndPreviousValue) {
  Rig rig;
  rig.responses["inspector.searchList"] = [](const json&) {
    return json{{"search", {{"id", 1}, {"count", 1}}}, {"matches", json::array({{{"address", 16}, {"value", 5}, {"previous", 4}}})}};
  };
  const auto result = rig.run("emu_search", {{"action", "list"}, {"id", 1}, {"limit", 10}});
  EXPECT_EQ(rig.paramsOf("inspector.searchList"), (json{{"id", 1}, {"limit", 10}}));
  EXPECT_EQ(trailingTextOf(result), "$0010  值 5  上次 4");
}

TEST(McpCheatTool, ACodeIsSentAsIsAndAnAddressMeansAFreezeByDefault) {
  Rig rig;
  rig.responses["cheats.add"] = [](const json&) { return json{{"cheat", {{"id", 1}, {"kind", "patch"}, {"address", 32771}, {"value", 5}, {"width", 1}, {"enabled", true}}}}; };
  static_cast<void>(rig.run("emu_cheat", {{"action", "add"}, {"code", "SXIOPO"}}));
  EXPECT_EQ(rig.paramsOf("cheats.add"), (json{{"code", "SXIOPO"}}));

  Rig freezing;
  freezing.responses["cheats.add"] = [](const json&) { return json{{"cheat", {{"id", 1}, {"kind", "freeze"}, {"address", 117}, {"value", 9}, {"width", 1}, {"enabled", true}}}}; };
  const auto result = freezing.run("emu_cheat", {{"action", "add"}, {"address", 117}, {"value", 9}, {"name", "生命"}});
  EXPECT_EQ(freezing.paramsOf("cheats.add"), (json{{"kind", "freeze"}, {"name", "生命"}, {"address", 117}, {"value", 9}}));
  EXPECT_EQ(jsonPartOf(result)["cheat"]["address"], "$0075");
  EXPECT_EQ(trailingTextOf(result), "#1  freeze  $0075 = $09  已启用");
}

TEST(McpCheatTool, AWideFreezeSendsTheWidthAndShowsTheValueWithAllItsDigits) {
  Rig rig;
  rig.responses["cheats.add"] = [](const json&) { return json{{"cheat", {{"id", 2}, {"kind", "freeze"}, {"address", 117}, {"value", 4660}, {"width", 2}, {"enabled", true}}}}; };
  const auto result = rig.run("emu_cheat", {{"action", "add"}, {"address", 117}, {"value", 4660}, {"width", 2}});
  EXPECT_EQ(rig.paramsOf("cheats.add"), (json{{"kind", "freeze"}, {"address", 117}, {"value", 4660}, {"width", 2}}));
  EXPECT_EQ(jsonPartOf(result)["cheat"]["value"], "$1234");
}

TEST(McpCheatTool, ListReportsTheMasterSwitchAndOneLinePerCheat) {
  Rig rig;
  rig.responses["cheats.list"] = [](const json&) {
    return json{{"available", true}, {"powered", true}, {"enabled", false}, {"limit", 64}, {"cheats", json::array({{{"id", 1}, {"kind", "freeze"}, {"address", 117}, {"value", 9}, {"width", 1}, {"enabled", true}}})}};
  };
  const auto result = rig.run("emu_cheat", json::object());
  EXPECT_EQ(jsonPartOf(result)["count"], 1);
  EXPECT_EQ(jsonPartOf(result)["masterEnabled"], false);
  EXPECT_EQ(trailingTextOf(result), "#1  freeze  $0075 = $09  已启用");
}

TEST(McpCheatTool, AddingWithoutAnAddressAndValueIsRejected) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_cheat", {{"action", "add"}, {"address", 117}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_cheat", {{"action", "add"}, {"value", 9}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_cheat", {{"action", "enable"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_cheat", {{"action", "decode"}})), ember::shared::SchemaError);
}

TEST(McpCheatTool, DecodeShowsTheKindAddressAndValueAsHex) {
  Rig rig;
  rig.responses["cheats.decode"] = [](const json&) { return json{{"kind", "patch"}, {"address", 32771}, {"value", 5}, {"width", 1}, {"compare", 7}}; };
  const auto output = jsonPartOf(rig.run("emu_cheat", {{"action", "decode"}, {"code", "SXIOPO"}}));
  EXPECT_EQ(output["kind"], "patch");
  EXPECT_EQ(output["address"], "$8003");
  EXPECT_EQ(output["value"], "$05");
  EXPECT_EQ(output["compare"], "$07");
}

TEST(McpCheatTool, EnableAndDisableSendTheFlagAndRemoveAndClearUseTheirRequests) {
  Rig rig;
  rig.responses["cheats.update"] = [](const json& params) { return json{{"cheat", {{"id", params["id"]}, {"kind", "freeze"}, {"address", 1}, {"value", 2}, {"width", 1}, {"enabled", params["enabled"]}}}}; };
  const auto result = rig.run("emu_cheat", {{"action", "disable"}, {"id", 4}});
  EXPECT_EQ(rig.paramsOf("cheats.update"), (json{{"id", 4}, {"enabled", false}}));
  EXPECT_NE(trailingTextOf(result).find("已停用"), std::string::npos);
  static_cast<void>(rig.run("emu_cheat", {{"action", "remove"}, {"id", 4}}));
  EXPECT_EQ(rig.paramsOf("cheats.remove"), (json{{"id", 4}}));
  static_cast<void>(rig.run("emu_cheat", {{"action", "clear"}}));
  EXPECT_EQ(rig.countOf("cheats.clear"), 1u);
}

TEST(McpMemoryTool, FindTurnsWildcardsIntoAMask) {
  Rig rig;
  rig.responses["inspector.findMemory"] = [](const json&) { return json{{"total", 2}, {"addresses", json::array({49152, 49170})}}; };
  const auto result = rig.run("emu_memory", {{"action", "find"}, {"hex", "A9 ?? 8D"}});
  EXPECT_EQ(rig.paramsOf("inspector.findMemory"), (json{{"space", "cpu"}, {"pattern", json::array({169, 0, 141})}, {"mask", json::array({255, 0, 255})}}));
  EXPECT_EQ(jsonPartOf(result)["total"], 2);
  EXPECT_EQ(trailingTextOf(result), "$C000  $C012");
}

TEST(McpMemoryTool, FindTakesHexOrTextButNotBothAndRejectsBadBytes) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_memory", {{"action", "find"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_memory", {{"action", "find"}, {"hex", "A9"}, {"text", "x"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_memory", {{"action", "find"}, {"hex", "ZZ"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_memory", {{"action", "find"}, {"hex", "123"}})), ember::shared::SchemaError);
  static_cast<void>(rig.run("emu_memory", {{"action", "find"}, {"text", "AB"}}));
  EXPECT_EQ(rig.paramsOf("inspector.findMemory"), (json{{"space", "cpu"}, {"pattern", json::array({65, 66})}}));
}

TEST(McpMemoryTool, FillWritesInChunksOfSixtyFiveThousandFiveHundredThirtySixBytes) {
  Rig rig;
  const auto result = rig.run("emu_memory", {{"action", "fill"}, {"address", 0}, {"length", 70000}, {"value", 255}});
  EXPECT_EQ(rig.countOf("inspector.writeMemory"), 2u);
  const auto first = rig.paramsOf("inspector.writeMemory");
  EXPECT_EQ(first["address"], 0);
  EXPECT_EQ(first["bytes"].size(), 65536u);
  EXPECT_EQ(jsonPartOf(result)["value"], "$FF");
  EXPECT_THROW(static_cast<void>(rig.run("emu_memory", {{"action", "fill"}, {"address", 0}, {"length", 5}})), ember::shared::SchemaError);
}

TEST(McpMemoryTool, SnapshotThenDiffListsTheChangedBytes) {
  Rig rig;
  int reads = 0;
  rig.responses["inspector.readMemory"] = [&reads](const json&) { return binaryResult(++reads == 1 ? std::vector<std::uint8_t>{1, 2, 3} : std::vector<std::uint8_t>{1, 9, 3}); };
  static_cast<void>(rig.run("emu_memory", {{"action", "snapshot"}, {"name", "before"}, {"address", 16}, {"length", 3}}));
  EXPECT_EQ(rig.paramsOf("inspector.readMemory"), (json{{"space", "cpu"}, {"address", 16}, {"length", 3}}));
  const auto result = rig.run("emu_memory", {{"action", "diff"}, {"name", "before"}});
  EXPECT_EQ(jsonPartOf(result)["changed"], 1);
  EXPECT_EQ(trailingTextOf(result), "$0011  $02 -> $09");
}

TEST(McpMemoryTool, DiffNeedsAnExistingSnapshot) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_memory", {{"action", "diff"}, {"name", "none"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_memory", {{"action", "diff"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_memory", {{"action", "dump"}})), ember::shared::SchemaError);
}

TEST(McpAccessTool, StartNeedsAnAddressAndGetWritesEachEntryAsALine) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_access", {{"action", "start"}})), ember::shared::SchemaError);
  static_cast<void>(rig.run("emu_access", {{"action", "start"}, {"address", 117}, {"endAddress", 118}, {"reads", false}}));
  EXPECT_EQ(rig.paramsOf("inspector.accessStart"), (json{{"address", 117}, {"endAddress", 118}, {"reads", false}}));
  rig.responses["inspector.accessGet"] = [](const json&) {
    return json{{"active", true}, {"total", 1}, {"dropped", 0}, {"entries", json::array({{{"kind", "write"}, {"pc", 32768}, {"minAddress", 117}, {"maxAddress", 117}, {"count", 3}, {"value", 9}, {"cycles", 100}}})}};
  };
  const auto result = rig.run("emu_access", json::object());
  EXPECT_EQ(trailingTextOf(result), "写  指令 $8000  地址 $0075  共 3 次  最近的值 $09  周期 100");
}

TEST(McpEvalTool, EachExpressionIsALineAndAWrongOneShowsItsError) {
  Rig rig;
  rig.responses["inspector.evaluate"] = [](const json&) {
    return json{{"results", json::array({{{"expression", "a"}, {"value", 10}}, {{"expression", "b +"}, {"error", "表达式不完整"}}})}};
  };
  const auto result = rig.run("emu_eval", {{"expressions", json::array({"a", "b +"})}});
  EXPECT_EQ(rig.paramsOf("inspector.evaluate"), (json{{"expressions", json::array({"a", "b +"})}}));
  EXPECT_EQ(trailingTextOf(result), "a = 10（$0A）\nb + = 错误：表达式不完整");
  EXPECT_THROW(static_cast<void>(rig.run("emu_eval", json::object())), ember::shared::SchemaError);
}

TEST(McpWatchTool, ListShowsWhichWatchesChangedSinceTheLastList) {
  Rig rig;
  int value = 1;
  rig.responses["inspector.evaluate"] = [&value](const json& params) {
    json results = json::array();
    for (const auto& expression : params["expressions"]) results.push_back({{"expression", expression}, {"value", value}});
    return json{{"results", results}};
  };
  const auto added = rig.run("emu_watch", {{"action", "add"}, {"expression", "[$10]"}, {"name", "生命"}});
  EXPECT_EQ(jsonPartOf(added)["id"], 1);
  const auto first = rig.run("emu_watch", json::object());
  EXPECT_EQ(jsonPartOf(first)["changed"], 0);
  value = 2;
  const auto second = rig.run("emu_watch", json::object());
  EXPECT_EQ(jsonPartOf(second)["changed"], 1);
  EXPECT_NE(trailingTextOf(second).find("变了（上次 1）"), std::string::npos);
  static_cast<void>(rig.run("emu_watch", {{"action", "remove"}, {"id", 1}}));
  EXPECT_THROW(static_cast<void>(rig.run("emu_watch", {{"action", "remove"}, {"id", 1}})), ember::shared::SchemaError);
}

TEST(McpWatchTool, AWrongExpressionIsNotAdded) {
  Rig rig;
  rig.responses["inspector.evaluate"] = [](const json&) { return json{{"results", json::array({{{"expression", "x"}, {"error", "没有这个名字"}}})}}; };
  EXPECT_THROW(static_cast<void>(rig.run("emu_watch", {{"action", "add"}, {"expression", "x"}})), ember::shared::SchemaError);
  const auto listed = rig.run("emu_watch", json::object());
  EXPECT_EQ(jsonPartOf(listed)["count"], 0);
}

TEST(McpPpuTool, TheImageIsReturnedInlineUnlessTurnedOff) {
  Rig rig;
  rig.responses["inspector.ppuView"] = [](const json&) { return binaryResult({137, 80, 78, 71}, json{{"view", "palette"}, {"width", 16}, {"height", 2}, {"scale", 1}}); };
  const auto inlineResult = rig.run("emu_ppu", {{"view", "palette"}});
  ASSERT_EQ(inlineResult.content.size(), 2u);
  EXPECT_EQ(inlineResult.content[1].at("type"), "image");
  EXPECT_EQ(inlineResult.content[1].at("mimeType"), "image/png");
  EXPECT_EQ(rig.paramsOf("inspector.ppuView"), (json{{"view", "palette"}}));
  const auto plain = rig.run("emu_ppu", {{"view", "palette"}, {"inline", false}, {"file", "pal.png"}});
  EXPECT_EQ(plain.content.size(), 1u);
  EXPECT_THROW(static_cast<void>(rig.run("emu_ppu", json::object())), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_ppu", {{"view", "palette"}, {"palette", 8}})), ember::shared::SchemaError);
}

TEST(McpAudioTool, MuteTurnsChannelNamesIntoAMaskAndStopNeedsAFile) {
  Rig rig;
  rig.responses["inspector.audioChannels"] = [](const json&) {
    return json{{"channels", json::array({{{"name", "pulse1"}, {"active", true}}, {{"name", "pulse2"}, {"active", false}}, {{"name", "triangle"}, {"active", true}}})}};
  };
  const auto result = rig.run("emu_audio", {{"action", "mute"}, {"channels", json::array({"pulse2", "triangle"})}});
  EXPECT_EQ(rig.paramsOf("inspector.audioMute"), (json{{"mask", 6}}));
  EXPECT_NE(trailingTextOf(result).find("pulse1"), std::string::npos);
  EXPECT_THROW(static_cast<void>(rig.run("emu_audio", {{"action", "mute"}, {"channels", json::array({"noise"})}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_audio", {{"action", "mute"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_audio", {{"action", "stop"}})), ember::shared::SchemaError);
  static_cast<void>(rig.run("emu_audio", {{"action", "record"}, {"maxSeconds", 5}}));
  EXPECT_EQ(rig.paramsOf("inspector.audioRecordStart"), (json{{"maxSeconds", 5}}));
}

TEST(McpAudioTool, StopReportsTheLengthInSeconds) {
  Rig rig;
  rig.responses["inspector.audioRecordStop"] = [](const json&) { return json{{"file", "D:/out/a.wav"}, {"sampleRate", 1000}, {"samples", 2500}, {"truncated", false}}; };
  const auto output = jsonPartOf(rig.run("emu_audio", {{"action", "stop"}, {"file", "a.wav"}}));
  EXPECT_EQ(rig.paramsOf("inspector.audioRecordStop"), (json{{"file", "a.wav"}}));
  EXPECT_DOUBLE_EQ(output["seconds"].get<double>(), 2.5);
}

TEST(McpSymbolsTool, ResolveWritesTheNameWithTheOffset) {
  Rig rig;
  rig.responses["inspector.symbolsResolve"] = [](const json&) { return json{{"symbols", json::array({{{"address", 32771}, {"name", "main"}, {"offset", 3}}})}}; };
  const auto result = rig.run("emu_symbols", {{"action", "resolve"}, {"address", 32771}});
  EXPECT_EQ(rig.paramsOf("inspector.symbolsResolve"), (json{{"addresses", json::array({32771})}, {"maxOffset", 255}}));
  EXPECT_EQ(jsonPartOf(result)["address"], "$8003");
  EXPECT_EQ(trailingTextOf(result), "main+3");
  EXPECT_THROW(static_cast<void>(rig.run("emu_symbols", {{"action", "resolve"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_symbols", {{"action", "load"}})), ember::shared::SchemaError);
}

TEST(McpSymbolsTool, FindListsTheSymbolsAndClearReportsTheCount) {
  Rig rig;
  rig.responses["inspector.symbolsFind"] = [](const json&) { return json{{"total", 2}, {"symbols", json::array({{{"address", 32768}, {"name", "reset"}}, {{"address", 32771}, {"name", "main"}}})}}; };
  rig.responses["inspector.symbolsClear"] = [](const json&) { return json{{"removed", 2}}; };
  const auto found = rig.run("emu_symbols", {{"query", "m"}, {"limit", 5}});
  EXPECT_EQ(rig.paramsOf("inspector.symbolsFind"), (json{{"query", "m"}, {"limit", 5}}));
  EXPECT_EQ(trailingTextOf(found), "$8000  reset\n$8003  main");
  EXPECT_EQ(jsonPartOf(rig.run("emu_symbols", {{"action", "clear"}}))["removed"], 2);
}

TEST(McpMapTool, EachRangeIsALineWithItsRegionAndOffset) {
  Rig rig;
  rig.responses["inspector.memoryMap"] = [](const json&) {
    return json{{"ranges", json::array({{{"first", 0}, {"last", 8191}, {"kind", "ram"}, {"region", "board.ram"}, {"offset", 0}, {"description", "内部 RAM"}},
                                       {{"first", 8192}, {"last", 16383}, {"kind", "register"}, {"description", "PPU 寄存器"}}})}};
  };
  const auto result = rig.run("emu_map", {{"granularity", 4096}});
  EXPECT_EQ(rig.paramsOf("inspector.memoryMap"), (json{{"space", "cpu"}, {"granularity", 4096}}));
  EXPECT_EQ(trailingTextOf(result), "$0000-$1FFF  ram  board.ram + $0000  内部 RAM\n$2000-$3FFF  register  PPU 寄存器");
}

TEST(McpMovieTool, ActionsMapToTheirRequestsAndStatusIsTheDefault) {
  Rig rig;
  rig.responses["inspector.movieStatus"] = [](const json&) { return json{{"movie", {{"mode", "idle"}, {"frame", 0}, {"events", 0}, {"frames", 0}, {"stored", false}}}}; };
  const auto status = rig.run("emu_movie", json::object());
  EXPECT_EQ(rig.paramsOf("inspector.movieStatus"), json::object());
  EXPECT_EQ(jsonPartOf(status)["mode"], "idle");

  static_cast<void>(rig.run("emu_movie", {{"action", "record"}, {"restart", true}}));
  EXPECT_EQ(rig.paramsOf("inspector.movieRecord"), (json{{"restart", true}}));
  static_cast<void>(rig.run("emu_movie", {{"action", "play"}}));
  EXPECT_EQ(rig.paramsOf("inspector.moviePlay"), (json{{"restart", false}}));
  static_cast<void>(rig.run("emu_movie", {{"action", "stop"}}));
  EXPECT_EQ(rig.countOf("inspector.movieStop"), 1u);
  static_cast<void>(rig.run("emu_movie", {{"action", "save"}, {"file", "run.json"}}));
  EXPECT_EQ(rig.paramsOf("inspector.movieSave"), (json{{"file", "run.json"}}));
  static_cast<void>(rig.run("emu_movie", {{"action", "load"}, {"file", "run.json"}}));
  EXPECT_EQ(rig.paramsOf("inspector.movieLoad"), (json{{"file", "run.json"}}));
}

TEST(McpMovieTool, ParametersOnlyFitTheirOwnActions) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_movie", {{"action", "stop"}, {"restart", true}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_movie", {{"action", "play"}, {"file", "a.json"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_movie", {{"action", "save"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_movie", {{"action", "rewind"}})), ember::shared::SchemaError);
}

TEST(McpStateTool, ExportAndImportUseTheStatesRequestsAndFileNames) {
  Rig rig;
  rig.responses["states.export"] = [](const json&) { return json{{"file", "D:/out/a.es"}, {"size", 4096}}; };
  const auto exported = rig.run("emu_state", {{"action", "export"}, {"file", "a.es"}});
  EXPECT_EQ(rig.paramsOf("states.export"), (json{{"file", "a.es"}}));
  EXPECT_EQ(jsonPartOf(exported)["size"], 4096);
  EXPECT_EQ(rig.countOf("runtime.status"), 0u);

  const auto imported = rig.run("emu_state", {{"action", "import"}, {"file", "a.es"}});
  EXPECT_EQ(rig.paramsOf("states.import"), (json{{"file", "a.es"}}));
  EXPECT_EQ(jsonPartOf(imported)["machine"], "fc");
}

TEST(McpStateTool, NameAndFileEachOnlyFitTheirOwnActions) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_state", {{"action", "export"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_state", {{"action", "export"}, {"file", "a.es"}, {"name", "x"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_state", {{"action", "save"}, {"name", "x"}, {"file", "a.es"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_state", {{"action", "save"}})), ember::shared::SchemaError);
}

}  // namespace
