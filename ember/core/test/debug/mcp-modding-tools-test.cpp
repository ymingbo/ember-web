/*
 * ------------------------------------------------------------------------
 * 名称：mcp-modding-tools-test.cpp
 * 说明：MCP 改写与研究类模拟器工具的测试：emu_disk、emu_rom、emu_text、emu_tiles、emu_disasm、
 *       emu_banks、emu_compare，发给核心的请求、参数检查与结果格式。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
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

  std::map<std::string, std::function<json(const json&)>> responses;
  std::vector<McpTool> tools;
  std::vector<std::pair<std::string, json>> calls;
};

std::string textOf(const McpToolResult& result, std::size_t index = 0) { return result.content.at(index).at("text").get<std::string>(); }

/** 一段二进制数据，放在结果的 data 字段里。 */
json binaryResult(const std::vector<std::uint8_t>& bytes, json base = json::object()) {
  base["data"] = json::binary(bytes);
  return base;
}

/** 让 inspector.listSpaces 与 readMemory 回答一块名为 space 的内存。 */
void serveMemory(Rig& rig, const std::string& space, std::vector<std::uint8_t> bytes) {
  rig.responses["inspector.listSpaces"] = [space, bytes](const json&) { return json{{"spaces", json::array({{{"id", space}, {"size", bytes.size()}, {"writable", false}, {"description", "测试用"}}})}}; };
  rig.responses["inspector.readMemory"] = [bytes](const json& params) {
    const auto address = params["address"].get<std::size_t>();
    const auto length = params["length"].get<std::size_t>();
    return binaryResult(std::vector<std::uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(address), bytes.begin() + static_cast<std::ptrdiff_t>(address + length)));
  };
}

// ------------------------------------------------------------------ emu_disk

TEST(McpDiskTool, ImagesListsTheMediaFolderAndListSplitsTheDirectoryPath) {
  Rig rig;
  static_cast<void>(rig.run("emu_disk", json::object()));
  EXPECT_EQ(rig.paramsOf("filemanager.tree"), (json{{"directory", ""}}));
  static_cast<void>(rig.run("emu_disk", {{"action", "list"}, {"image", "games/a.dsk"}, {"directory", "DIR/SUB"}}));
  EXPECT_EQ(rig.paramsOf("filemanager.list"), (json{{"image", "games/a.dsk"}, {"directory", json::array({"DIR", "SUB"})}}));
}

TEST(McpDiskTool, ExportImportDeleteAndRenameSendTheEntryPath) {
  Rig rig;
  static_cast<void>(rig.run("emu_disk", {{"action", "export"}, {"image", "a.dsk"}, {"entry", "DIR/A.TXT"}, {"file", "a.txt"}}));
  EXPECT_EQ(rig.paramsOf("filemanager.exportToOutput"), (json{{"image", "a.dsk"}, {"entry", json::array({"DIR", "A.TXT"})}, {"file", "a.txt"}}));
  static_cast<void>(rig.run("emu_disk", {{"action", "import"}, {"image", "a.dsk"}, {"name", "A.TXT"}, {"file", "a.txt"}, {"replace", true}}));
  EXPECT_EQ(rig.paramsOf("filemanager.importFromOutput"), (json{{"image", "a.dsk"}, {"directory", json::array()}, {"name", "A.TXT"}, {"file", "a.txt"}, {"replace", true}}));
  static_cast<void>(rig.run("emu_disk", {{"action", "delete"}, {"image", "a.dsk"}, {"entry", json::array({"A.TXT"})}}));
  EXPECT_EQ(rig.paramsOf("filemanager.remove"), (json{{"image", "a.dsk"}, {"entries", json::array({json::array({"A.TXT"})})}}));
  static_cast<void>(rig.run("emu_disk", {{"action", "rename"}, {"image", "a.dsk"}, {"entry", "A.TXT"}, {"name", "B.TXT"}}));
  EXPECT_EQ(rig.paramsOf("filemanager.rename"), (json{{"image", "a.dsk"}, {"entry", json::array({"A.TXT"})}, {"name", "B.TXT"}}));
}

TEST(McpDiskTool, RequiresTheImageAndTheEntryWhereTheActionNeedsThem) {
  Rig rig;
  EXPECT_THROW(static_cast<void>(rig.run("emu_disk", {{"action", "list"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_disk", {{"action", "export"}, {"image", "a.dsk"}, {"file", "a.txt"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_disk", {{"action", "delete"}, {"image", "a.dsk"}, {"entry", ""}})), ember::shared::SchemaError);
}

// ------------------------------------------------------------------ emu_rom

TEST(McpRomTool, WriteSendsParsedBytesOrAFileButNotBoth) {
  Rig rig;
  static_cast<void>(rig.run("emu_rom", {{"action", "write"}, {"address", "$10"}, {"hex", "EA 0xEA, $ea"}}));
  EXPECT_EQ(rig.paramsOf("inspector.romWrite"), (json{{"space", "cart.prg"}, {"address", 16}, {"bytes", json::array({234, 234, 234})}}));
  static_cast<void>(rig.run("emu_rom", {{"action", "write"}, {"space", "cart.chr"}, {"file", "font.bin"}}));
  EXPECT_EQ(rig.calls.back().second, (json{{"space", "cart.chr"}, {"file", "font.bin"}}));
  EXPECT_THROW(static_cast<void>(rig.run("emu_rom", {{"action", "write"}, {"hex", "00"}, {"file", "a.bin"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_rom", {{"action", "write"}})), ember::shared::SchemaError);
  EXPECT_THROW(static_cast<void>(rig.run("emu_rom", {{"action", "write"}, {"hex", "ZZ"}})), ember::shared::SchemaError);
}

TEST(McpRomTool, SavePatchAndRevertSendTheirParameters) {
  Rig rig;
  static_cast<void>(rig.run("emu_rom", {{"action", "save"}, {"file", "hack.nes"}}));
  EXPECT_EQ(rig.paramsOf("inspector.romSave"), (json{{"file", "hack.nes"}}));
  static_cast<void>(rig.run("emu_rom", {{"action", "makePatch"}, {"file", "hack.bps"}, {"format", "bps"}}));
  EXPECT_EQ(rig.paramsOf("inspector.romPatchCreate"), (json{{"file", "hack.bps"}, {"format", "bps"}}));
  static_cast<void>(rig.run("emu_rom", {{"action", "applyPatch"}, {"file", "fix.ips"}}));
  EXPECT_EQ(rig.paramsOf("inspector.romPatchApply"), (json{{"file", "fix.ips"}}));
  static_cast<void>(rig.run("emu_rom", {{"action", "revert"}, {"space", "cart.prg"}}));
  EXPECT_EQ(rig.paramsOf("inspector.romRevert"), (json{{"space", "cart.prg"}}));
  EXPECT_THROW(static_cast<void>(rig.run("emu_rom", {{"action", "save"}})), ember::shared::SchemaError);
}

// ------------------------------------------------------------------ emu_text

TEST(McpTextTool, RelativeSearchFindsTheWordWithoutKnowingTheTable) {
  Rig rig;
  // 码表里 A=0x0A，字母连续；“HELLO”的字节是 11 0E 15 15 18（H=0x11、E=0x0E、L=0x15、O=0x18）
  std::vector<std::uint8_t> memory(64, 0xFF);
  const std::vector<std::uint8_t> word = {0x11, 0x0E, 0x15, 0x15, 0x18};
  std::copy(word.begin(), word.end(), memory.begin() + 20);
  serveMemory(rig, "cart.prg", memory);
  const auto text = textOf(rig.run("emu_text", {{"action", "relative"}, {"text", "HELLO"}}));
  EXPECT_NE(text.find("\"total\": 1"), std::string::npos);
  EXPECT_NE(text.find("$0014"), std::string::npos);
  EXPECT_NE(text.find("11=H"), std::string::npos);
  EXPECT_NE(text.find("\"shift\": -55"), std::string::npos);
  EXPECT_THROW(static_cast<void>(rig.run("emu_text", {{"action", "relative"}, {"text", "HI"}})), ember::shared::SchemaError);
}

TEST(McpTextTool, DecodeAndEncodeUseTheTableAndEncodeRejectsUnknownCharacters) {
  Rig rig;
  serveMemory(rig, "cart.prg", {0x0A, 0x0B, 0xFF, 0x0A, 0x77});
  const std::string table = "0A=A\n0B=B\n/FF";
  const auto decoded = textOf(rig.run("emu_text", {{"action", "decode"}, {"address", 0}, {"length", 5}, {"table", table}}));
  EXPECT_NE(decoded.find("AB<END>"), std::string::npos);
  EXPECT_NE(decoded.find("A[77]"), std::string::npos);
  const auto encoded = textOf(rig.run("emu_text", {{"action", "encode"}, {"text", "BAB"}, {"table", table}, {"terminator", "FF"}}));
  EXPECT_NE(encoded.find("0B 0A 0B FF"), std::string::npos);
  EXPECT_THROW(static_cast<void>(rig.run("emu_text", {{"action", "encode"}, {"text", "BAZ"}, {"table", table}})), ember::shared::SchemaError);
  // 码表格式不对
  EXPECT_THROW(static_cast<void>(rig.run("emu_text", {{"action", "encode"}, {"text", "A"}, {"table", "0=A"}})), ember::shared::SchemaError);
}

TEST(McpTextTool, PointersSearchesTheLittleEndianValueAndExtractReadsEveryString) {
  Rig rig;
  // 偏移 0 起是两项指针 $8008、$800B（小端），偏移 8 起是 “AB\0”，11 起是 “B\0”
  std::vector<std::uint8_t> memory = {0x08, 0x80, 0x0B, 0x80, 0, 0, 0, 0, 0x0A, 0x0B, 0x00, 0x0B, 0x00};
  serveMemory(rig, "cart.prg", memory);
  rig.responses["inspector.findMemory"] = [](const json&) { return json{{"total", 1}, {"addresses", json::array({0})}}; };
  const auto pointers = textOf(rig.run("emu_text", {{"action", "pointers"}, {"target", 8}, {"base", "$8000"}}));
  EXPECT_EQ(rig.paramsOf("inspector.findMemory")["pattern"], json::array({8, 128}));
  EXPECT_NE(pointers.find("$0000"), std::string::npos);

  const auto extracted = textOf(rig.run("emu_text", {{"action", "extract"}, {"address", 0}, {"count", 2}, {"base", "$8000"}, {"table", "0A=A\n0B=B"}, {"terminator", "00"}}));
  EXPECT_NE(extracted.find("#0  $8008 -> $0008  AB"), std::string::npos);
  EXPECT_NE(extracted.find("#1  $800B -> $000B  B"), std::string::npos);
  EXPECT_THROW(static_cast<void>(rig.run("emu_text", {{"action", "extract"}, {"address", 0}, {"count", 2}, {"base", "$8000"}})), ember::shared::SchemaError);
}

// ------------------------------------------------------------------ emu_tiles

TEST(McpTilesTool, ExportTurnsABankIntoAnAddressRangeAndReturnsThePicture) {
  Rig rig;
  rig.responses["inspector.tilesExport"] = [](const json&) { return binaryResult({0x89, 'P', 'N', 'G'}, json{{"width", 128}, {"height", 128}, {"tiles", 256}, {"length", 4096}}); };
  const auto result = rig.run("emu_tiles", {{"action", "export"}, {"bank", 2}, {"banks", 2}, {"scale", 2}, {"palette", json::array({"000000", "555555", "AAAAAA", "FFFFFF"})}});
  const auto sent = rig.paramsOf("inspector.tilesExport");
  EXPECT_EQ(sent["space"], "cart.chr");
  EXPECT_EQ(sent["address"], 8192);
  EXPECT_EQ(sent["length"], 8192);
  EXPECT_EQ(sent["scale"], 2);
  ASSERT_EQ(result.content.size(), 2u);
  EXPECT_EQ(result.content[1].at("mimeType"), "image/png");
}

TEST(McpTilesTool, ImportSendsTheFileAndTheFormat) {
  Rig rig;
  rig.responses["inspector.tilesImport"] = [](const json&) { return json{{"tiles", 256}, {"written", 4096}, {"rom", true}}; };
  const auto text = textOf(rig.run("emu_tiles", {{"action", "import"}, {"file", "chr0.png"}, {"bank", 1}, {"format", "1bpp"}, {"tileWidth", 16}, {"tileHeight", 16}}));
  EXPECT_EQ(rig.paramsOf("inspector.tilesImport"), (json{{"space", "cart.chr"}, {"file", "chr0.png"}, {"address", 4096}, {"format", "1bpp"}, {"tileWidth", 16}, {"tileHeight", 16}}));
  EXPECT_NE(text.find("\"rom\": true"), std::string::npos);
  EXPECT_THROW(static_cast<void>(rig.run("emu_tiles", {{"action", "import"}})), ember::shared::SchemaError);
}

// ------------------------------------------------------------------ emu_disasm

TEST(McpDisasmTool, SourceSendsTheBankLayout) {
  Rig rig;
  rig.responses["inspector.romDisassemble"] = [](const json&) { return json{{"file", "C:/out/game.s"}, {"banks", 2}, {"codeBytes", 10}, {"dataBytes", 5}, {"labels", 1}, {"lines", 20}}; };
  const auto text = textOf(rig.run("emu_disasm", {{"file", "game.s"}, {"cdl", "game.cdl"}, {"org", "$8000"}, {"bankSize", 16384}, {"lastBankOrg", "$C000"}}));
  EXPECT_EQ(rig.paramsOf("inspector.romDisassemble"), (json{{"file", "game.s"}, {"cdl", "game.cdl"}, {"org", 32768}, {"bankSize", 16384}, {"lastBankOrg", 49152}}));
  EXPECT_NE(text.find("\"banks\": 2"), std::string::npos);
  EXPECT_THROW(static_cast<void>(rig.run("emu_disasm", json::object())), ember::shared::SchemaError);
}

TEST(McpDisasmTool, XrefFindsCallsAndStoresAndFiltersByKind) {
  Rig rig;
  // 偏移 2 处 JSR $C123，偏移 8 处 STA $C123
  std::vector<std::uint8_t> memory = {0xEA, 0xEA, 0x20, 0x23, 0xC1, 0xEA, 0xEA, 0xEA, 0x8D, 0x23, 0xC1, 0xEA};
  serveMemory(rig, "cart.prg", memory);
  const auto all = textOf(rig.run("emu_disasm", {{"action", "xref"}, {"target", "$C123"}}));
  EXPECT_NE(all.find("\"total\": 2"), std::string::npos);
  EXPECT_NE(all.find("$0002  JSR $C123  call"), std::string::npos);
  EXPECT_NE(all.find("$0008  STA $C123  write"), std::string::npos);
  const auto calls = textOf(rig.run("emu_disasm", {{"action", "xref"}, {"target", "$C123"}, {"kind", "call"}}));
  EXPECT_NE(calls.find("\"total\": 1"), std::string::npos);
  EXPECT_EQ(calls.find("STA"), std::string::npos);
}

// ------------------------------------------------------------------ emu_banks

TEST(McpBanksTool, RecordsOnlyTheFramesWhereTheMappingChanged) {
  Rig rig;
  int samples = 0;
  rig.responses["runtime.run"] = [](const json&) { return json{{"frames", 1}, {"stopped", "completed"}}; };
  rig.responses["inspector.memoryMap"] = [&samples](const json&) {
    ++samples;
    // 第 1 次是开始时，第 3 次采样（第 2 帧后）换了 bank
    const int offset = samples >= 3 ? 0x8000 : 0;
    return json{{"ranges", json::array({{{"first", 32768}, {"last", 49151}, {"kind", "rom"}, {"region", "cart.prg"}, {"offset", offset}, {"description", ""}}})}};
  };
  const auto text = textOf(rig.run("emu_banks", {{"frames", 4}}));
  EXPECT_NE(text.find("\"changes\": 1"), std::string::npos);
  EXPECT_NE(text.find("第 2 帧映射变了"), std::string::npos);
  EXPECT_NE(text.find("$8000-$BFFF  cart.prg + $8000"), std::string::npos);
}

// ------------------------------------------------------------------ emu_compare

TEST(McpCompareTool, ScreenReportsTheChangedPixelsAndTheirBoundingBox) {
  Rig rig;
  std::vector<std::uint8_t> frame(16 * 16 * 4, 0);
  rig.responses["output.screenshot"] = [&frame](const json&) { return binaryResult(frame, json{{"width", 16}, {"height", 16}}); };
  static_cast<void>(rig.run("emu_compare", {{"action", "shot"}, {"name", "before"}}));
  const auto same = textOf(rig.run("emu_compare", {{"action", "screen"}, {"name", "before"}}));
  EXPECT_NE(same.find("画面完全相同"), std::string::npos);
  frame[(4 * 16 + 5) * 4] = 200;
  frame[(6 * 16 + 9) * 4 + 1] = 100;
  const auto changed = textOf(rig.run("emu_compare", {{"action", "screen"}, {"name", "before"}}));
  EXPECT_NE(changed.find("\"changedPixels\": 2"), std::string::npos);
  EXPECT_NE(changed.find("\"x\": 5"), std::string::npos);
  EXPECT_NE(changed.find("\"width\": 5"), std::string::npos);
  EXPECT_NE(changed.find("\"height\": 3"), std::string::npos);
  EXPECT_THROW(static_cast<void>(rig.run("emu_compare", {{"action", "screen"}, {"name", "nobody"}})), ember::shared::SchemaError);
}

TEST(McpCompareTool, StateDiffListsTheChangedFieldsOnly) {
  Rig rig;
  std::int64_t a = 1;
  rig.responses["inspector.getState"] = [&a](const json&) {
    return json{{"states", json::array({{{"module", "cpu"}, {"writable", true}, {"fields", json::array({json{{"name", "a"}, {"value", a}}, json{{"name", "x"}, {"value", 7}}})}}})}};
  };
  static_cast<void>(rig.run("emu_compare", {{"action", "state"}, {"name", "s1"}}));
  EXPECT_NE(textOf(rig.run("emu_compare", {{"action", "stateDiff"}, {"name", "s1"}})).find("状态完全相同"), std::string::npos);
  a = 5;
  const auto diff = textOf(rig.run("emu_compare", {{"action", "stateDiff"}, {"name", "s1"}}));
  EXPECT_NE(diff.find("cpu.a  1"), std::string::npos);
  EXPECT_NE(diff.find("-> 5"), std::string::npos);
  EXPECT_EQ(diff.find("cpu.x"), std::string::npos);
}

}  // namespace
