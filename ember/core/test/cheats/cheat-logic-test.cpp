/*
 * ------------------------------------------------------------------------
 * 名称：cheat-logic-test.cpp
 * 说明：金手指的纯逻辑测试：Game Genie 与十六进制码的解析、文本清单、内容检查、RAM 地址段、
 *       JSON 文件编码与解码、磁盘上的金手指文件。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：不需要主机与核心。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "contracts/cheats/cheat-error.hpp"
#include "infra/cheats/disk-cheat-store.hpp"
#include "infra/cheats/json-cheat-codec.hpp"
#include "logic/cheats/cheat-code.hpp"
#include "logic/cheats/cheat-list-text.hpp"
#include "logic/cheats/cheat-rules.hpp"
#include "logic/cheats/game-genie.hpp"
#include "logic/cheats/ram-ranges.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace api = ember::contracts::cheats;
namespace logic = ember::logic::cheats;
using ember::shared::CoreError;

TEST(GameGenie, ASixLetterCodeHasNoCompareValue) {
  const auto decoded = logic::decodeGameGenie("GOSSIP");
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->kind, api::CheatKind::Patch);
  EXPECT_EQ(decoded->address, 0xD1DD);
  EXPECT_EQ(decoded->value, 0x14u);
  EXPECT_EQ(decoded->width, 1u);
  EXPECT_FALSE(decoded->compare.has_value());
}

TEST(GameGenie, AnEightLetterCodeCarriesTheCompareValue) {
  const auto decoded = logic::decodeGameGenie("APZLGITY");
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->address, 0xB524);
  EXPECT_EQ(decoded->value, 0x10u);
  ASSERT_TRUE(decoded->compare.has_value());
  EXPECT_EQ(*decoded->compare, 0x76);
}

TEST(GameGenie, CaseSpacesAndDashesDoNotMatterButOtherInputIsRejected) {
  const auto plain = logic::decodeGameGenie("GOSSIP");
  const auto loose = logic::decodeGameGenie("gos-sip ");
  ASSERT_TRUE(loose.has_value());
  EXPECT_EQ(loose->address, plain->address);
  EXPECT_EQ(loose->value, plain->value);
  EXPECT_FALSE(logic::decodeGameGenie("GOSSI").has_value());
  EXPECT_FALSE(logic::decodeGameGenie("GOSSIPB").has_value());
  EXPECT_FALSE(logic::decodeGameGenie("GOSSIQ").has_value());
  EXPECT_FALSE(logic::decodeGameGenie("GOSSIPAPZ").has_value());
}

TEST(CheatCode, AddressColonValueIsAFreezeWhoseWidthFollowsTheDigitCount) {
  const auto one = logic::parseCheatCode("0075:63");
  ASSERT_TRUE(one.has_value());
  EXPECT_EQ(one->kind, api::CheatKind::Freeze);
  EXPECT_EQ(one->address, 0x75);
  EXPECT_EQ(one->value, 0x63u);
  EXPECT_EQ(one->width, 1u);
  EXPECT_FALSE(one->compare.has_value());

  const auto two = logic::parseCheatCode(" $0075:0063 ");
  ASSERT_TRUE(two.has_value());
  EXPECT_EQ(two->value, 0x63u);
  EXPECT_EQ(two->width, 2u);

  const auto four = logic::parseCheatCode("0x75:12345678");
  ASSERT_TRUE(four.has_value());
  EXPECT_EQ(four->address, 0x75);
  EXPECT_EQ(four->value, 0x12345678u);
  EXPECT_EQ(four->width, 4u);
}

TEST(CheatCode, AQuestionMarkMakesAPatchWithAnOptionalCompareValue) {
  const auto compared = logic::parseCheatCode("8003?07:05");
  ASSERT_TRUE(compared.has_value());
  EXPECT_EQ(compared->kind, api::CheatKind::Patch);
  EXPECT_EQ(compared->address, 0x8003);
  EXPECT_EQ(compared->value, 5u);
  ASSERT_TRUE(compared->compare.has_value());
  EXPECT_EQ(*compared->compare, 7);

  const auto plain = logic::parseCheatCode("8003?:05");
  ASSERT_TRUE(plain.has_value());
  EXPECT_EQ(plain->kind, api::CheatKind::Patch);
  EXPECT_FALSE(plain->compare.has_value());
}

TEST(CheatCode, OtherShapesAreRejected) {
  EXPECT_TRUE(logic::parseCheatCode("GOSSIP").has_value());
  EXPECT_FALSE(logic::parseCheatCode("").has_value());
  EXPECT_FALSE(logic::parseCheatCode("0075:").has_value());
  // 值的位数只能是 2、4、8。
  EXPECT_FALSE(logic::parseCheatCode("0075:6").has_value());
  EXPECT_FALSE(logic::parseCheatCode("0075:123").has_value());
  // 地址最多 4 位，不是十六进制的也不行。
  EXPECT_FALSE(logic::parseCheatCode("12345:00").has_value());
  EXPECT_FALSE(logic::parseCheatCode("00G5:00").has_value());
  // 补丁只改一个字节，比较值最多两位。
  EXPECT_FALSE(logic::parseCheatCode("8003?07:0505").has_value());
  EXPECT_FALSE(logic::parseCheatCode("8003?007:05").has_value());
}

TEST(CheatListText, EveryLineIsACodeFollowedByAnOptionalNameAndOtherLinesAreCounted) {
  const std::string text = "# 注释\r\nGOSSIP 无限生命\n0075:63\n\nbad line\n;x\n//y\nSXIOPO  \n";
  const logic::ParsedCheatList parsed = logic::parseCheatList(text);
  ASSERT_EQ(parsed.specs.size(), 3u);
  EXPECT_EQ(parsed.invalid, 1u);
  EXPECT_EQ(parsed.specs[0].kind, api::CheatKind::Patch);
  EXPECT_EQ(parsed.specs[0].code, "GOSSIP");
  EXPECT_EQ(parsed.specs[0].name, "无限生命");
  EXPECT_EQ(parsed.specs[1].kind, api::CheatKind::Freeze);
  EXPECT_EQ(parsed.specs[1].name, "");
  EXPECT_EQ(parsed.specs[2].code, "SXIOPO");
  EXPECT_EQ(parsed.specs[2].name, "");
}

TEST(CheatListText, AFileHeaderMarkIsIgnored) {
  const logic::ParsedCheatList parsed = logic::parseCheatList("\xEF\xBB\xBF" "0075:63\n");
  ASSERT_EQ(parsed.specs.size(), 1u);
  EXPECT_EQ(parsed.invalid, 0u);
}

TEST(CheatListText, ANameIsCutBelowTheLimitWithoutSplittingACharacter) {
  EXPECT_EQ(logic::limitCheatName(std::string(64, 'a')).size(), 64u);
  EXPECT_EQ(logic::limitCheatName(std::string(70, 'a')).size(), 64u);
  std::string chinese;
  for (int index = 0; index < 22; ++index) chinese += "生";
  const std::string_view cut = logic::limitCheatName(chinese);
  EXPECT_EQ(cut.size(), 63u);
  EXPECT_EQ(cut, chinese.substr(0, 63));
}

TEST(CheatRules, ContentIsCheckedForWidthValueCompareAndAddress) {
  api::CheatSpec spec;
  spec.address = 0x75;
  spec.value = 99;
  EXPECT_FALSE(logic::checkCheatSpec(spec).has_value());

  api::CheatSpec badWidth = spec;
  badWidth.width = 3;
  EXPECT_TRUE(logic::checkCheatSpec(badWidth).has_value());

  api::CheatSpec wide = spec;
  wide.width = 2;
  wide.value = 0xFFFF;
  EXPECT_FALSE(logic::checkCheatSpec(wide).has_value());
  wide.value = 0x10000;
  EXPECT_TRUE(logic::checkCheatSpec(wide).has_value());

  api::CheatSpec tooBig = spec;
  tooBig.value = 256;
  EXPECT_TRUE(logic::checkCheatSpec(tooBig).has_value());

  api::CheatSpec compared = spec;
  compared.compare = 1;
  EXPECT_TRUE(logic::checkCheatSpec(compared).has_value());
  compared.kind = api::CheatKind::Patch;
  EXPECT_FALSE(logic::checkCheatSpec(compared).has_value());
  compared.width = 2;
  EXPECT_TRUE(logic::checkCheatSpec(compared).has_value());

  api::CheatSpec edge = spec;
  edge.address = 0xFFFF;
  EXPECT_FALSE(logic::checkCheatSpec(edge).has_value());
  edge.width = 2;
  EXPECT_TRUE(logic::checkCheatSpec(edge).has_value());
}

TEST(CheatRules, NormalizingCutsTheNameAndTheCodeAndTwoSpecsAreTheSameWhenTheEffectMatches) {
  api::CheatSpec spec;
  spec.name = std::string(80, 'x');
  spec.code = std::string(40, 'y');
  logic::normalizeCheatSpec(spec);
  EXPECT_EQ(spec.name.size(), 64u);
  EXPECT_EQ(spec.code.size(), 32u);

  api::CheatSpec left;
  left.address = 0x75;
  left.value = 9;
  api::CheatSpec right = left;
  right.name = "另一个名字";
  EXPECT_TRUE(logic::sameCheat(left, right));
  right.value = 10;
  EXPECT_FALSE(logic::sameCheat(left, right));
}

TEST(RamRanges, MirrorsOfTheSameStorageAreDroppedAndOnlyRamIsKept) {
  using Entry = ember::contracts::inspector::MemoryMapEntry;
  const std::vector<Entry> entries{
      {0x0000, 0x07FF, "ram", "board.ram", 0, ""},        {0x0800, 0x0FFF, "ram", "board.ram", 0, ""},        {0x1000, 0x17FF, "ram", "board.ram", 0, ""},
      {0x1800, 0x1FFF, "ram", "board.ram", 0, ""},        {0x2000, 0x3FFF, "register", "chip.ppu", 0, ""},    {0x6000, 0x7FFF, "ram", "cart.prg-ram", 0, ""},
      {0x8000, 0xFFFF, "rom", "cart.prg-rom", 0, ""},
  };
  const auto ranges = logic::uniqueRamRanges(entries);
  ASSERT_EQ(ranges.size(), 2u);
  EXPECT_EQ(ranges[0].first, 0x0000u);
  EXPECT_EQ(ranges[0].last, 0x07FFu);
  EXPECT_EQ(ranges[1].first, 0x6000u);
  EXPECT_EQ(ranges[1].last, 0x7FFFu);
}

TEST(RamRanges, AnEntryThatOverlapsOnlyPartlyKeepsTheNewPart) {
  using Entry = ember::contracts::inspector::MemoryMapEntry;
  const std::vector<Entry> entries{{0x0000, 0x00FF, "ram", "board.ram", 0x000, ""}, {0x0100, 0x02FF, "ram", "board.ram", 0x080, ""}};
  const auto ranges = logic::uniqueRamRanges(entries);
  ASSERT_EQ(ranges.size(), 2u);
  EXPECT_EQ(ranges[0].first, 0x0000u);
  EXPECT_EQ(ranges[0].last, 0x00FFu);
  EXPECT_EQ(ranges[1].first, 0x0180u);
  EXPECT_EQ(ranges[1].last, 0x02FFu);
}

api::CheatEntry entryOf(api::CheatKind kind, std::uint16_t address, std::uint32_t value, unsigned width, bool enabled) {
  api::CheatEntry entry;
  entry.spec.kind = kind;
  entry.spec.address = address;
  entry.spec.value = value;
  entry.spec.width = width;
  entry.enabled = enabled;
  return entry;
}

TEST(JsonCheatCodec, EveryFieldSurvivesAnEncodeAndDecodeRoundTrip) {
  api::CheatEntry freeze = entryOf(api::CheatKind::Freeze, 0x0075, 0x0063, 2, false);
  freeze.spec.name = "生命";
  api::CheatEntry patch = entryOf(api::CheatKind::Patch, 0x8003, 5, 1, true);
  patch.spec.compare = 7;
  patch.spec.code = "SXIOPO";

  const ember::infra::cheats::JsonCheatCodec codec;
  const auto file = codec.decode(codec.encode({freeze, patch}));
  ASSERT_TRUE(file.has_value());
  EXPECT_EQ(file->skipped, 0u);
  ASSERT_EQ(file->cheats.size(), 2u);
  EXPECT_EQ(file->cheats[0].spec.kind, api::CheatKind::Freeze);
  EXPECT_EQ(file->cheats[0].spec.address, 0x0075);
  EXPECT_EQ(file->cheats[0].spec.value, 0x63u);
  EXPECT_EQ(file->cheats[0].spec.width, 2u);
  EXPECT_EQ(file->cheats[0].spec.name, "生命");
  EXPECT_FALSE(file->cheats[0].enabled);
  EXPECT_EQ(file->cheats[1].spec.kind, api::CheatKind::Patch);
  ASSERT_TRUE(file->cheats[1].spec.compare.has_value());
  EXPECT_EQ(*file->cheats[1].spec.compare, 7);
  EXPECT_EQ(file->cheats[1].spec.code, "SXIOPO");
  EXPECT_TRUE(file->cheats[1].enabled);
}

TEST(JsonCheatCodec, AnItemThatDoesNotFitIsSkippedAndAMissingWidthMeansOneByte) {
  const ember::infra::cheats::JsonCheatCodec codec;
  const auto file = codec.decode(R"({"format":"ember-cheats","version":1,"cheats":[{"kind":"freeze","address":70000,"value":1},{"kind":"patch","address":32768,"value":1,"compare":2},"x"]})");
  ASSERT_TRUE(file.has_value());
  EXPECT_EQ(file->skipped, 2u);
  ASSERT_EQ(file->cheats.size(), 1u);
  EXPECT_EQ(file->cheats[0].spec.width, 1u);
  EXPECT_TRUE(file->cheats[0].enabled);
}

TEST(JsonCheatCodec, TextThatIsNotACheatFileIsRefusedAndAFileHeaderMarkIsAccepted) {
  const ember::infra::cheats::JsonCheatCodec codec;
  EXPECT_FALSE(codec.decode("not json").has_value());
  EXPECT_FALSE(codec.decode(R"({"a":1})").has_value());
  EXPECT_FALSE(codec.decode(R"({"format":"ember-cheats","version":2,"cheats":[]})").has_value());
  EXPECT_FALSE(codec.decode(R"({"format":"ember-cheats","version":1})").has_value());
  EXPECT_TRUE(codec.decode(std::string("\xEF\xBB\xBF") + R"({"format":"ember-cheats","version":1,"cheats":[]})").has_value());
}

class DiskCheatStoreTest : public testing::Test {
 protected:
  void SetUp() override { root_ = std::filesystem::temp_directory_path() / ("ember-cheat-store-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())); }
  void TearDown() override {
    std::error_code error;
    std::filesystem::remove_all(root_, error);
  }
  std::filesystem::path root_;
};

TEST_F(DiskCheatStoreTest, AGameFileIsSavedLoadedAndErasedUnderASafeName) {
  ember::infra::cheats::DiskCheatStore store(root_ / "cheats");
  EXPECT_FALSE(store.loadGame("fc:AB/CD").has_value());
  store.saveGame("fc:AB/CD", "内容");
  EXPECT_TRUE(std::filesystem::exists(root_ / "cheats" / "fc_AB_CD.json"));
  const auto loaded = store.loadGame("fc:AB/CD");
  ASSERT_TRUE(loaded.has_value());
  EXPECT_EQ(*loaded, "内容");
  store.eraseGame("fc:AB/CD");
  EXPECT_FALSE(store.loadGame("fc:AB/CD").has_value());
  EXPECT_NO_THROW(store.eraseGame("fc:AB/CD"));
}

TEST_F(DiskCheatStoreTest, AUserFileIsWrittenAndReadBackAndProblemsUseTheFileFailedCode) {
  ember::infra::cheats::DiskCheatStore store(root_ / "cheats");
  const auto path = (root_ / "export" / "list.json").u8string();
  const std::string text(path.begin(), path.end());
  store.writeFile(text, "hello");
  EXPECT_EQ(store.readFile(text, 100), "hello");
  try {
    static_cast<void>(store.readFile(text, 3));
    FAIL() << "超过上限应该被拒绝";
  } catch (const CoreError& error) {
    EXPECT_EQ(error.code(), api::ERROR_FILE_FAILED);
  }
  try {
    const auto missing = (root_ / "missing.json").u8string();
    static_cast<void>(store.readFile(std::string(missing.begin(), missing.end()), 100));
    FAIL() << "不存在的文件应该被拒绝";
  } catch (const CoreError& error) {
    EXPECT_EQ(error.code(), api::ERROR_FILE_FAILED);
  }
}

}  // namespace
