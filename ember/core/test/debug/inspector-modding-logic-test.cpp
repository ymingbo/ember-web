/*
 * ------------------------------------------------------------------------
 * 名称：inspector-modding-logic-test.cpp
 * 说明：改写与研究工具背后的算法测试：IPS 与 BPS 补丁的生成与应用、图块编解码、PNG 解码、按代码标记
 *       反汇编整块 PRG。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：都是不碰文件与机器的纯算法，直接调用函数。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "contracts/hardware/machine-debugger.hpp"
#include "contracts/inspector/inspector-error.hpp"
#include "infra/output/png-decoder.hpp"
#include "infra/output/png-screenshot-service.hpp"
#include "logic/inspector/rom-disassembler.hpp"
#include "logic/inspector/rom-patch.hpp"
#include "logic/inspector/tile-codec.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace inspector = ember::logic::inspector;
namespace hw = ember::contracts::hardware;
using ember::shared::CoreError;

/** 可重复的伪随机字节。 */
std::vector<std::uint8_t> patternBytes(std::size_t size, std::uint32_t seed = 12345) {
  std::vector<std::uint8_t> bytes(size);
  std::uint32_t state = seed;
  for (auto& byte : bytes) {
    state = state * 1664525U + 1013904223U;
    byte = static_cast<std::uint8_t>(state >> 24U);
  }
  return bytes;
}

/** 调用并取出抛出的错误码；没抛出时返回空。 */
template <typename Action>
std::string errorCodeOf(const Action& action) {
  try {
    action();
  } catch (const CoreError& error) {
    return std::string(error.code());
  }
  return {};
}

// ------------------------------------------------------------------ 补丁

TEST(RomPatch, IpsRoundTripsAndOnlyCarriesTheChangedRuns) {
  const auto original = patternBytes(1000);
  auto modified = original;
  modified[10] ^= 0xFF;
  modified[11] ^= 0xFF;
  modified[500] ^= 0x01;
  modified[999] ^= 0x80;
  const auto patch = inspector::createIps(original, modified);
  EXPECT_EQ(std::string(patch.begin(), patch.begin() + 5), "PATCH");
  EXPECT_EQ(std::string(patch.end() - 3, patch.end()), "EOF");
  EXPECT_LT(patch.size(), 60U);
  EXPECT_EQ(inspector::detectPatchFormat(patch), inspector::PatchFormat::Ips);
  EXPECT_EQ(inspector::applyPatch(original, patch), modified);
}

TEST(RomPatch, IpsAvoidsARecordWhoseOffsetSpellsEof) {
  std::vector<std::uint8_t> original(0x454F46 + 16, 0);
  auto modified = original;
  modified[0x454F46] = 0x42;
  const auto patch = inspector::createIps(original, modified);
  EXPECT_EQ(inspector::applyPatch(original, patch), modified);
}

TEST(RomPatch, BpsRoundTripsAndChecksTheSourceAndThePatchItself) {
  const auto original = patternBytes(4096);
  auto modified = original;
  for (std::size_t index = 100; index < 140; ++index) modified[index] = static_cast<std::uint8_t>(index);
  modified[4095] ^= 0x55;
  const auto patch = inspector::createBps(original, modified);
  EXPECT_EQ(inspector::detectPatchFormat(patch), inspector::PatchFormat::Bps);
  EXPECT_EQ(inspector::applyPatch(original, patch), modified);

  // 补丁自身的校验
  auto damaged = patch;
  damaged[10] ^= 0xFF;
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::applyPatch(original, damaged)); }), std::string(ember::contracts::inspector::ERROR_INVALID_PATCH));
  // 原文件不一致
  auto other = original;
  other[0] ^= 1;
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::applyPatch(other, patch)); }), std::string(ember::contracts::inspector::ERROR_INVALID_PATCH));
}

TEST(RomPatch, RejectsPatchesThatChangeTheSizeAndFilesThatAreNotPatches) {
  const auto original = patternBytes(64);
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::createIps(original, patternBytes(65))); }), std::string(ember::contracts::inspector::ERROR_INVALID_PATCH));
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::createBps(original, patternBytes(65))); }), std::string(ember::contracts::inspector::ERROR_INVALID_PATCH));
  const std::vector<std::uint8_t> garbage = {'N', 'O', 'P', 'E'};
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::detectPatchFormat(garbage)); }), std::string(ember::contracts::inspector::ERROR_INVALID_PATCH));
  // IPS 里的记录超出文件：会改变大小
  std::vector<std::uint8_t> beyond = {'P', 'A', 'T', 'C', 'H', 0x00, 0x00, 0x7F, 0x00, 0x02, 1, 2, 'E', 'O', 'F'};
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::applyPatch(original, beyond)); }), std::string(ember::contracts::inspector::ERROR_INVALID_PATCH));
}

// ------------------------------------------------------------------ 图块

TEST(TileCodec, ADecodedPlanarTileHasTheExpectedPixels) {
  std::vector<std::uint8_t> tile(16, 0);
  tile[0] = 0x80;  // 第 0 行低位平面：最左边的像素
  tile[8] = 0x80;  // 第 0 行高位平面：最左边的像素，两个平面合起来是颜色 3
  tile[1] = 0x40;  // 第 1 行低位平面：左数第二个像素，颜色 1
  const auto image = inspector::renderTiles(tile, inspector::TileFormat{}, 16, inspector::defaultTilePalette(), 1);
  ASSERT_EQ(image.width, 8U);
  ASSERT_EQ(image.height, 8U);
  EXPECT_EQ(image.tiles, 1U);
  EXPECT_EQ(image.rgba[0], 0xFF);                // (0,0) 颜色 3：白
  EXPECT_EQ(image.rgba[4], 0x00);                // (1,0) 颜色 0：黑
  EXPECT_EQ(image.rgba[(1 * 8 + 1) * 4], 0x55);  // (1,1) 颜色 1：深灰
}

TEST(TileCodec, EveryFormatRoundTripsThroughAPictureWithScaling) {
  const inspector::TilePalette palette = {{{0x10, 0x20, 0x30}, {0x80, 0x00, 0x00}, {0x00, 0x90, 0x00}, {0xF0, 0xF0, 0xF0}}};
  struct Case {
    inspector::TileFormat format;
    std::size_t tiles;
  };
  std::vector<Case> cases;
  cases.push_back({{inspector::TileKind::TwoBitPlanar, 8, 8, false}, 37});
  cases.push_back({{inspector::TileKind::TwoBitInterleaved, 8, 8, false}, 12});
  cases.push_back({{inspector::TileKind::OneBit, 8, 8, false}, 20});
  cases.push_back({{inspector::TileKind::OneBit, 8, 8, true}, 20});
  cases.push_back({{inspector::TileKind::OneBit, 16, 16, false}, 9});
  for (const Case& item : cases) {
    auto bytes = patternBytes(item.format.bytesPerTile() * item.tiles, 7);
    // 两个格式的第 0 与第 3 种颜色之外的值回不来，1 位格式只保留每个位
    const auto image = inspector::renderTiles(bytes, item.format, 6, palette, 3);
    const auto back = inspector::parseTiles(image.rgba, image.width, image.height, item.format, palette, 3);
    // 图片按每行 6 个图块补齐，多出来的图块是 0
    ASSERT_GE(back.size(), bytes.size());
    EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), back.begin())) << "格式 " << static_cast<int>(item.format.kind);
    EXPECT_TRUE(std::all_of(back.begin() + static_cast<std::ptrdiff_t>(bytes.size()), back.end(), [](std::uint8_t byte) { return byte == 0; }));
  }
}

TEST(TileCodec, RejectsBadFormatsAndPicturesThatDoNotFitTheTiles) {
  const auto palette = inspector::defaultTilePalette();
  inspector::TileFormat bad;
  bad.kind = inspector::TileKind::OneBit;
  bad.tileWidth = 12;
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::renderTiles(patternBytes(16), bad, 4, palette, 1)); }), std::string(ember::contracts::inspector::ERROR_INVALID_TILES));
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::renderTiles(patternBytes(16), inspector::TileFormat{}, 0, palette, 1)); }), std::string(ember::contracts::inspector::ERROR_INVALID_TILES));
  const std::vector<std::uint8_t> rgba(10 * 8 * 4, 0);
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::parseTiles(rgba, 10, 8, inspector::TileFormat{}, palette, 1)); }), std::string(ember::contracts::inspector::ERROR_INVALID_TILES));
}

// ------------------------------------------------------------------ PNG

TEST(PngDecoder, DecodesWhatTheScreenshotEncoderWrites) {
  std::vector<std::uint8_t> rgba(9 * 5 * 4, 255);
  for (std::size_t pixel = 0; pixel < 9 * 5; ++pixel) {
    rgba[pixel * 4] = static_cast<std::uint8_t>(pixel * 5);
    rgba[pixel * 4 + 1] = static_cast<std::uint8_t>(255 - pixel * 3);
    rgba[pixel * 4 + 2] = static_cast<std::uint8_t>(pixel);
  }
  const auto png = ember::infra::output::encodeRgbaToPng(rgba, 9, 5);
  const auto decoded = ember::infra::output::decodePngToRgba(png);
  EXPECT_EQ(decoded.width, 9U);
  EXPECT_EQ(decoded.height, 5U);
  EXPECT_EQ(decoded.rgba, rgba);
}

TEST(PngDecoder, RejectsFilesThatAreNotPng) {
  const std::vector<std::uint8_t> text = {'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd', '!'};
  EXPECT_FALSE(errorCodeOf([&] { static_cast<void>(ember::infra::output::decodePngToRgba(text)); }).empty());
  auto png = ember::infra::output::encodeRgbaToPng(std::vector<std::uint8_t>(4 * 4 * 4, 255), 4, 4);
  png.resize(png.size() / 2);
  EXPECT_FALSE(errorCodeOf([&] { static_cast<void>(ember::infra::output::decodePngToRgba(png)); }).empty());
}

// ------------------------------------------------------------------ 反汇编

/** 所有行拼起来，方便查找。 */
std::string joined(const std::vector<std::string>& lines) {
  std::string text;
  for (const auto& line : lines) text += line + "\n";
  return text;
}

TEST(RomDisassembler, WritesInstructionsLabelsAndDataBytesFromTheFlags) {
  // $8000 LDA #$01、$8002 JSR $8008、$8005 JMP $8000、$8008 INX、$8009 RTS、
  // $800A BNE $800A，其余是数据
  std::vector<std::uint8_t> prg(0x20, 0xAA);
  const std::vector<std::uint8_t> code = {0xA9, 0x01, 0x20, 0x08, 0x80, 0x4C, 0x00, 0x80, 0xE8, 0x60, 0xD0, 0xFE};
  std::copy(code.begin(), code.end(), prg.begin());
  std::vector<std::uint8_t> flags(prg.size(), hw::CDL_DATA);
  std::fill(flags.begin(), flags.begin() + static_cast<std::ptrdiff_t>(code.size()), hw::CDL_CODE);
  inspector::DisassembleOptions options;
  options.bankSize = 0x20;
  const auto result = inspector::disassemblePrg(prg, flags, options);
  const auto text = joined(result.lines);
  EXPECT_EQ(result.banks, 1U);
  EXPECT_EQ(result.codeBytes, code.size());
  EXPECT_EQ(result.dataBytes, prg.size() - code.size());
  EXPECT_EQ(result.labels, 3U);
  EXPECT_NE(text.find(".segment \"BANK00\""), std::string::npos);
  EXPECT_NE(text.find("    LDA #$01"), std::string::npos);
  EXPECT_NE(text.find("    JSR sub_00_8008"), std::string::npos);
  EXPECT_NE(text.find("sub_00_8008:\n    INX"), std::string::npos);
  EXPECT_NE(text.find("    JMP loc_00_8000"), std::string::npos);
  EXPECT_NE(text.find("loc_00_8000:\n    LDA"), std::string::npos);
  EXPECT_NE(text.find("    BNE loc_00_800A"), std::string::npos);
  EXPECT_NE(text.find("    .byte $AA,$AA"), std::string::npos);
}

TEST(RomDisassembler, ResolvesCallsIntoTheFixedLastBank) {
  std::vector<std::uint8_t> prg(32, 0xEA);
  prg[0] = 0x20;  // JSR $C000：在第二个（固定）bank 的开头
  prg[1] = 0x00;
  prg[2] = 0xC0;
  prg[16] = 0x60;  // 固定 bank 的第一个字节：RTS
  std::vector<std::uint8_t> flags(32, hw::CDL_DATA);
  flags[0] = flags[1] = flags[2] = hw::CDL_CODE;
  flags[16] = hw::CDL_CODE;
  inspector::DisassembleOptions options;
  options.bankSize = 16;
  options.lastBankOrg = 0xC000;
  const auto text = joined(inspector::disassemblePrg(prg, flags, options).lines);
  EXPECT_NE(text.find(".segment \"BANK01\""), std::string::npos);
  EXPECT_NE(text.find("    JSR sub_01_C000"), std::string::npos);
  EXPECT_NE(text.find("sub_01_C000:\n    RTS"), std::string::npos);
}

TEST(RomDisassembler, ForcesAbsoluteAddressingForZeroPageValuesAndLeavesUnofficialOpcodesAsData) {
  std::vector<std::uint8_t> prg = {0xAD, 0x10, 0x00, 0x02, 0xEA};  // LDA $0010（绝对）、非官方指令 $02、NOP
  std::vector<std::uint8_t> flags(prg.size(), hw::CDL_CODE);
  inspector::DisassembleOptions options;
  options.bankSize = 5;
  const auto text = joined(inspector::disassemblePrg(prg, flags, options).lines);
  EXPECT_NE(text.find("    LDA a:$0010"), std::string::npos);
  EXPECT_NE(text.find("    .byte $02"), std::string::npos);
  EXPECT_NE(text.find("    NOP"), std::string::npos);
}

TEST(RomDisassembler, RejectsFlagsThatAreNotForThisPrg) {
  const std::vector<std::uint8_t> prg(16, 0);
  const std::vector<std::uint8_t> flags(15, 0);
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(inspector::disassemblePrg(prg, flags, {})); }), std::string(ember::contracts::inspector::ERROR_INVALID_CDL));
}

}  // namespace
