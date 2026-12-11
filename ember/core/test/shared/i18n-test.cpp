/*
 * ------------------------------------------------------------------------
 * 名称：i18n-test.cpp
 * 说明：多语言的测试：语言匹配、取译文与回退、占位符替换、复数规则、临时语言。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：用测试语言包替换真实的语言包，不依赖具体译文；每个用例结束时恢复语言与语言包。
 * ------------------------------------------------------------------------
 */

#include "shared/i18n/i18n.hpp"

#include <gtest/gtest.h>

#include <thread>

namespace ember::i18n {
namespace {

// 键必须按字节顺序排序：“你好”(E4BD A0) 在“再见”(E5 86 8D) 之前，复数键在它的原文之后
const CatalogEntry kEnglishEntries[] = {
    {"你好", "Hello"},
    {"再见", "Goodbye"},
    {"文件数\037one", "{count} file"},
    {"文件数\037other", "{count} files"},
    {"欢迎 {name}", "Welcome {name}"},
};
const CatalogEntry kTraditionalEntries[] = {{"你好", "你好（繁）"}};
const CatalogEntry kRussianEntries[] = {
    {"文件数\037few", "{count} файла"},
    {"文件数\037many", "{count} файлов"},
    {"文件数\037one", "{count} файл"},
    {"文件数\037other", "{count} файла"},
};
const Catalog kEnglish = {kEnglishEntries, 5};
const Catalog kTraditional = {kTraditionalEntries, 1};
const Catalog kRussian = {kRussianEntries, 4};

/** 每个用例开始与结束时：语言回到简体中文，换上测试语言包。 */
class I18nTest : public ::testing::Test {
 protected:
  void SetUp() override {
    setLanguage(Language::ZhHans);
    useCatalogForTesting(Language::En, &kEnglish);
    useCatalogForTesting(Language::ZhHant, &kTraditional);
    useCatalogForTesting(Language::Ru, &kRussian);
  }
  void TearDown() override {
    setLanguage(Language::ZhHans);
    useCatalogForTesting(Language::En, nullptr);
    useCatalogForTesting(Language::ZhHant, nullptr);
    useCatalogForTesting(Language::Ru, nullptr);
  }
};

TEST(I18nMatch, ChineseSplitsIntoSimplifiedAndTraditionalByRegionAndScript) {
  EXPECT_EQ(matchLanguage("zh-CN"), Language::ZhHans);
  EXPECT_EQ(matchLanguage("zh-SG"), Language::ZhHans);
  EXPECT_EQ(matchLanguage("zh-Hans"), Language::ZhHans);
  EXPECT_EQ(matchLanguage("zh-Hans-CN"), Language::ZhHans);
  EXPECT_EQ(matchLanguage("zh"), Language::ZhHans);
  EXPECT_EQ(matchLanguage("zh-TW"), Language::ZhHant);
  EXPECT_EQ(matchLanguage("zh-HK"), Language::ZhHant);
  EXPECT_EQ(matchLanguage("zh-MO"), Language::ZhHant);
  EXPECT_EQ(matchLanguage("zh-Hant"), Language::ZhHant);
  EXPECT_EQ(matchLanguage("zh-Hant-HK"), Language::ZhHant);
  EXPECT_EQ(matchLanguage("ZH_tw"), Language::ZhHant) << "大小写与下划线都认";
}

TEST(I18nMatch, OtherLanguagesMatchByPrimaryTagAndUnknownOnesBecomeEnglish) {
  EXPECT_EQ(matchLanguage("ja-JP"), Language::Ja);
  EXPECT_EQ(matchLanguage("ko-KR"), Language::Ko);
  EXPECT_EQ(matchLanguage("de-AT"), Language::De);
  EXPECT_EQ(matchLanguage("fr-CA"), Language::Fr);
  EXPECT_EQ(matchLanguage("ru-RU"), Language::Ru);
  EXPECT_EQ(matchLanguage("en-US"), Language::En);
  EXPECT_EQ(matchLanguage("pt-BR"), Language::En);
  EXPECT_EQ(matchLanguage(""), Language::En);
}

TEST(I18nMatch, ThePreferredListTakesTheFirstSupportedLanguage) {
  EXPECT_EQ(matchLanguage(std::vector<std::string>{"es-ES", "ja-JP", "en-US"}), Language::Ja);
  EXPECT_EQ(matchLanguage(std::vector<std::string>{"es-ES", "pt-BR"}), Language::En);
  EXPECT_EQ(matchLanguage(std::vector<std::string>{}), Language::En);
}

TEST(I18nMatch, SavedTagsRoundTripAndAnythingElseIsRejected) {
  for (const LanguageInfo& info : languages()) {
    Language found = Language::En;
    ASSERT_TRUE(languageFromTag(info.tag, found)) << info.tag;
    EXPECT_EQ(found, info.id);
    EXPECT_STREQ(tagOf(info.id), info.tag);
  }
  Language found = Language::En;
  EXPECT_FALSE(languageFromTag("zh-CN", found)) << "只认完整的支持标签";
  EXPECT_FALSE(languageFromTag("", found));
}

TEST_F(I18nTest, SimplifiedChineseReturnsTheSourceTextAsIs) {
  EXPECT_STREQ(tr("你好"), "你好");
  EXPECT_STREQ(tr("没有登记的文字"), "没有登记的文字");
}

TEST_F(I18nTest, OtherLanguagesLookUpTheCatalogAndMissingTextsFallBack) {
  setLanguage(Language::En);
  EXPECT_STREQ(tr("你好"), "Hello");
  EXPECT_STREQ(tr("没有登记的文字"), "没有登记的文字") << "英语也没有时退回原文";
  setLanguage(Language::Ja);
  EXPECT_STREQ(tr("你好"), "Hello") << "日语没有语言包时先退回英语";
  setLanguage(Language::ZhHant);
  EXPECT_STREQ(tr("你好"), "你好（繁）");
  EXPECT_STREQ(tr("再见"), "再见") << "繁体中文缺译文时退回原文，不退回英语";
}

TEST_F(I18nTest, FormatReplacesNamedPlaceholdersAndKeepsUnknownOnes) {
  EXPECT_EQ(format("{a} 与 {b}", {{"a", "甲"}, {"b", 2}}), "甲 与 2");
  EXPECT_EQ(format("{a}{a}", {{"a", "x"}}), "xx");
  EXPECT_EQ(format("{没有} 与 {a", {{"a", "x"}}), "{没有} 与 {a") << "未知的名称与不成对的括号原样保留";
  EXPECT_EQ(format("无占位符", {}), "无占位符");
}

TEST_F(I18nTest, TrfTranslatesThenReplaces) {
  EXPECT_EQ(trf("欢迎 {name}", {{"name", "Ember"}}), "欢迎 Ember");
  setLanguage(Language::En);
  EXPECT_EQ(trf("欢迎 {name}", {{"name", "Ember"}}), "Welcome Ember");
}

TEST(I18nPlural, CategoriesFollowTheLanguageRules) {
  EXPECT_STREQ(pluralCategory(Language::ZhHans, 1), "other");
  EXPECT_STREQ(pluralCategory(Language::Ja, 5), "other");
  EXPECT_STREQ(pluralCategory(Language::Ko, 1), "other");
  EXPECT_STREQ(pluralCategory(Language::En, 1), "one");
  EXPECT_STREQ(pluralCategory(Language::En, 0), "other");
  EXPECT_STREQ(pluralCategory(Language::En, 2), "other");
  EXPECT_STREQ(pluralCategory(Language::De, 1), "one");
  EXPECT_STREQ(pluralCategory(Language::Fr, 0), "one");
  EXPECT_STREQ(pluralCategory(Language::Fr, 1), "one");
  EXPECT_STREQ(pluralCategory(Language::Fr, 2), "other");
  for (const auto [count, expected] : {std::pair<long long, const char*>{1, "one"}, {2, "few"}, {4, "few"}, {5, "many"}, {11, "many"}, {12, "many"}, {14, "many"}, {21, "one"}, {22, "few"}, {25, "many"}, {101, "one"}, {111, "many"}, {0, "many"}}) {
    EXPECT_STREQ(pluralCategory(Language::Ru, count), expected) << count;
  }
}

TEST_F(I18nTest, TrnPicksTheFormAndProvidesCount) {
  EXPECT_EQ(trn("文件数", 3), "文件数") << "简体中文只有原文一种形式";
  setLanguage(Language::En);
  EXPECT_EQ(trn("文件数", 1), "1 file");
  EXPECT_EQ(trn("文件数", 3), "3 files");
  setLanguage(Language::Ru);
  EXPECT_EQ(trn("文件数", 1), "1 файл");
  EXPECT_EQ(trn("文件数", 3), "3 файла");
  EXPECT_EQ(trn("文件数", 5), "5 файлов");
  EXPECT_EQ(trn("文件数", 21), "21 файл");
}

TEST_F(I18nTest, TrnFallsBackToTheOtherFormAndKeepsExtraArguments) {
  setLanguage(Language::En);
  EXPECT_EQ(trn("{count} 个 {kind}", 2, {{"kind", "项"}}), "2 个 项") << "没有译文时用原文，额外的占位符照常替换";
}

TEST_F(I18nTest, AScopedLanguageOnlyChangesThisThreadUntilItIsDestroyed) {
  setLanguage(Language::ZhHans);
  {
    ScopedLanguage scoped(Language::En);
    EXPECT_EQ(language(), Language::En);
    EXPECT_STREQ(tr("你好"), "Hello");
    Language otherThread = Language::En;
    std::thread([&] { otherThread = language(); }).join();
    EXPECT_EQ(otherThread, Language::ZhHans) << "别的线程不受影响";
    {
      ScopedLanguage nested(Language::Ru);
      EXPECT_EQ(language(), Language::Ru);
    }
    EXPECT_EQ(language(), Language::En) << "嵌套的临时语言结束后回到外层的";
  }
  EXPECT_EQ(language(), Language::ZhHans);
  EXPECT_STREQ(tr("你好"), "你好");
}

TEST_F(I18nTest, TheProcessLanguageChangesWhatEveryThreadSees) {
  setLanguage(Language::En);
  Language seen = Language::ZhHans;
  std::thread([&] { seen = language(); }).join();
  EXPECT_EQ(seen, Language::En);
}

TEST(I18nLanguages, EveryLanguageHasATagAndANativeName) {
  EXPECT_EQ(languages().size(), kLanguageCount);
  for (const LanguageInfo& info : languages()) {
    EXPECT_GT(std::string(info.tag).size(), 0U);
    EXPECT_GT(std::string(info.nativeName).size(), 0U);
  }
}

}  // namespace
}  // namespace ember::i18n
