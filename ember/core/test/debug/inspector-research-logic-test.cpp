/*
 * ------------------------------------------------------------------------
 * 名称：inspector-research-logic-test.cpp
 * 说明：检查器研究功能的纯逻辑测试：符号表、WAV 编码、录像文件的编码与解码。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：不需要主机与核心。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "contracts/inspector/inspector-error.hpp"
#include "infra/inspector/json-movie-codec.hpp"
#include "logic/inspector/symbol-table.hpp"
#include "logic/inspector/wav-file.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace api = ember::contracts::inspector;
namespace hw = ember::contracts::hardware;
namespace rt = ember::contracts::runtime;
using ember::shared::CoreError;

TEST(SymbolTable, ResolveTakesTheNearestSymbolAtOrBeforeTheAddressWithinTheOffsetLimit) {
  ember::logic::inspector::SymbolTable table;
  table.load({{"reset", 0x8000}, {"main", 0x8010}, {"irq", 0xFFFE}}, true);
  const auto exact = table.resolve(0x8010, 0);
  ASSERT_TRUE(exact.has_value());
  EXPECT_EQ(exact->name, "main");
  EXPECT_EQ(exact->offset, 0u);
  const auto inside = table.resolve(0x8013, 16);
  ASSERT_TRUE(inside.has_value());
  EXPECT_EQ(inside->name, "main");
  EXPECT_EQ(inside->offset, 3u);
  EXPECT_FALSE(table.resolve(0x8013, 2).has_value());
  EXPECT_FALSE(table.resolve(0x7FFF, 255).has_value());
}

TEST(SymbolTable, AnAddressWithSeveralNamesResolvesToTheShortestOne) {
  ember::logic::inspector::SymbolTable table;
  table.load({{"very_long_name", 0x9000}, {"short", 0x9000}}, true);
  EXPECT_EQ(table.resolve(0x9002, 8)->name, "short");
}

TEST(SymbolTable, FindIgnoresCaseSortsByAddressAndCountsTheWholeMatch) {
  ember::logic::inspector::SymbolTable table;
  table.load({{"PlayerX", 0x0090}, {"playerY", 0x0080}, {"score", 0x0070}}, true);
  std::size_t total = 0;
  const auto found = table.find("PLAYER", 1, total);
  EXPECT_EQ(total, 2u);
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0].name, "playerY");
  EXPECT_EQ(table.find("", 10, total).size(), 3u);
}

TEST(SymbolTable, ReplaceDropsTheOldSymbolsAndAppendKeepsThemWithinTheLimit) {
  ember::logic::inspector::SymbolTable table;
  table.load({{"a", 1}}, true);
  table.load({{"b", 2}}, false);
  EXPECT_EQ(table.size(), 2u);
  table.load({{"c", 3}}, true);
  EXPECT_EQ(table.size(), 1u);
  std::vector<api::SymbolInfo> tooMany(ember::logic::inspector::SymbolTable::MAX_SYMBOLS + 1, api::SymbolInfo{"x", 0});
  try {
    table.load(std::move(tooMany), true);
    FAIL() << "超过上限应该被拒绝";
  } catch (const CoreError& error) {
    EXPECT_EQ(error.code(), api::ERROR_SYMBOL_LIMIT);
  }
  EXPECT_EQ(table.size(), 1u);
}

/** 小端读 32 位。 */
std::uint32_t read32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  return static_cast<std::uint32_t>(bytes[offset]) | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

TEST(WavFile, WritesA44ByteHeaderAndClampedSixteenBitSamples) {
  const auto wav = ember::logic::inspector::encodeWavMono16({0.0F, 1.0F, -1.0F, 2.0F}, 44100);
  ASSERT_EQ(wav.size(), 44u + 8u);
  EXPECT_EQ(std::string(wav.begin(), wav.begin() + 4), "RIFF");
  EXPECT_EQ(read32(wav, 4), 36u + 8u);
  EXPECT_EQ(std::string(wav.begin() + 8, wav.begin() + 16), "WAVEfmt ");
  EXPECT_EQ(read32(wav, 24), 44100u);
  EXPECT_EQ(read32(wav, 28), 88200u);
  EXPECT_EQ(std::string(wav.begin() + 36, wav.begin() + 40), "data");
  EXPECT_EQ(read32(wav, 40), 8u);
  const auto sample = [&](std::size_t index) { return static_cast<std::int16_t>(wav[44 + index * 2] | (wav[45 + index * 2] << 8)); };
  EXPECT_EQ(sample(0), 0);
  EXPECT_EQ(sample(1), 32767);
  EXPECT_EQ(sample(2), -32767);
  EXPECT_EQ(sample(3), 32767);
}

/** 各种输入记录的一段录像。 */
rt::MovieData sampleMovie() {
  rt::MovieData movie;
  movie.frames = 120;
  rt::MovieEvent key;
  key.frame = 3;
  key.input = hw::KeyInput{"KeyA", true};
  movie.events.push_back(key);
  rt::MovieEvent pad;
  pad.frame = 5;
  pad.pad = true;
  pad.port = 1;
  pad.buttons = 0x81;
  movie.events.push_back(pad);
  rt::MovieEvent mouse;
  mouse.frame = 9;
  hw::MouseInput move;
  move.kind = hw::MouseKind::Down;
  move.x = 10.5;
  move.y = 20.25;
  move.dx = -1.5;
  move.dy = 2;
  move.buttons = 1;
  mouse.input = move;
  movie.events.push_back(mouse);
  rt::MovieEvent gamepad;
  gamepad.frame = 9;
  hw::GamepadInput state;
  state.index = 1;
  state.connected = true;
  state.buttons = {true, false, true};
  state.axes = {0.5, -1.0};
  state.id = "Pad (Vendor 1)";
  gamepad.input = state;
  movie.events.push_back(gamepad);
  return movie;
}

TEST(MovieFile, EveryKindOfRecordSurvivesEncodingAndDecoding) {
  const ember::infra::inspector::JsonMovieCodec codec;
  const auto movie = sampleMovie();
  const auto decoded = codec.decode(codec.encode(movie));
  EXPECT_EQ(decoded.frames, 120u);
  ASSERT_EQ(decoded.events.size(), 4u);

  const auto* key = std::get_if<hw::KeyInput>(&decoded.events[0].input);
  ASSERT_NE(key, nullptr);
  EXPECT_EQ(key->code, "KeyA");
  EXPECT_TRUE(key->down);
  EXPECT_EQ(decoded.events[0].frame, 3u);

  EXPECT_TRUE(decoded.events[1].pad);
  EXPECT_EQ(decoded.events[1].port, 1u);
  EXPECT_EQ(decoded.events[1].buttons, 0x81);

  const auto* mouse = std::get_if<hw::MouseInput>(&decoded.events[2].input);
  ASSERT_NE(mouse, nullptr);
  EXPECT_EQ(mouse->kind, hw::MouseKind::Down);
  EXPECT_DOUBLE_EQ(mouse->x, 10.5);
  EXPECT_DOUBLE_EQ(mouse->y, 20.25);
  EXPECT_DOUBLE_EQ(mouse->dx, -1.5);
  EXPECT_EQ(mouse->buttons, 1);

  const auto* gamepad = std::get_if<hw::GamepadInput>(&decoded.events[3].input);
  ASSERT_NE(gamepad, nullptr);
  EXPECT_EQ(gamepad->index, 1);
  EXPECT_TRUE(gamepad->connected);
  EXPECT_EQ(gamepad->buttons, (std::vector<bool>{true, false, true}));
  EXPECT_EQ(gamepad->axes, (std::vector<double>{0.5, -1.0}));
  EXPECT_EQ(gamepad->id, "Pad (Vendor 1)");
}

TEST(MovieFile, DecodingSortsTheRecordsByFrameKeepingTheFileOrderWithinAFrame) {
  const std::string text = R"({"format":"ember-movie","version":1,"frames":10,"events":[
    {"f":4,"kind":"key","code":"KeyB","down":true},
    {"f":2,"kind":"key","code":"KeyA","down":true},
    {"f":4,"kind":"key","code":"KeyC","down":false}]})";
  const ember::infra::inspector::JsonMovieCodec codec;
  const auto decoded = codec.decode(std::vector<std::uint8_t>(text.begin(), text.end()));
  ASSERT_EQ(decoded.events.size(), 3u);
  EXPECT_EQ(std::get<hw::KeyInput>(decoded.events[0].input).code, "KeyA");
  EXPECT_EQ(std::get<hw::KeyInput>(decoded.events[1].input).code, "KeyB");
  EXPECT_EQ(std::get<hw::KeyInput>(decoded.events[2].input).code, "KeyC");
}

TEST(MovieFile, ABrokenFileIsRejectedWithTheInvalidMovieCode) {
  const std::vector<std::string> broken = {
      "不是 JSON",
      R"({"format":"other","version":1,"frames":1,"events":[]})",
      R"({"format":"ember-movie","version":2,"frames":1,"events":[]})",
      R"({"format":"ember-movie","version":1,"events":[]})",
      R"({"format":"ember-movie","version":1,"frames":1,"events":[{"kind":"key","code":"A","down":true}]})",
      R"({"format":"ember-movie","version":1,"frames":1,"events":[{"f":0,"kind":"dance"}]})",
      R"({"format":"ember-movie","version":1,"frames":1,"events":[{"f":0,"kind":"pad","port":9,"buttons":1}]})",
      R"({"format":"ember-movie","version":1,"frames":1,"events":[{"f":0,"kind":"mouse","action":"jump"}]})",
  };
  const ember::infra::inspector::JsonMovieCodec codec;
  for (const auto& text : broken) {
    try {
      static_cast<void>(codec.decode(std::vector<std::uint8_t>(text.begin(), text.end())));
      ADD_FAILURE() << "应该被拒绝：" << text;
    } catch (const CoreError& error) {
      EXPECT_EQ(error.code(), api::ERROR_INVALID_MOVIE) << text;
    }
  }
}

}  // namespace
