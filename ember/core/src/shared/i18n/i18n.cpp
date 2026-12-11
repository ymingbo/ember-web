/*
 * ------------------------------------------------------------------------
 * 名称：i18n.cpp
 * 说明：多语言的实现：语言匹配、语言包查找、占位符替换与复数规则。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：语言包是按键排序的静态数组，用二分查找；复数规则取自 Unicode CLDR 的整数部分。
 * ------------------------------------------------------------------------
 */


#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <utility>

#include "shared/i18n/i18n.hpp"



namespace ember::i18n {

namespace generated {
extern const Catalog kCatalogZhHant;
extern const Catalog kCatalogEn;
extern const Catalog kCatalogJa;
extern const Catalog kCatalogKo;
extern const Catalog kCatalogDe;
extern const Catalog kCatalogFr;
extern const Catalog kCatalogRu;
}  // namespace generated

namespace {

/** 复数形式的键里，原文与类别之间的分隔符。 */
constexpr char kPluralSeparator = '\037';

std::atomic<int> processLanguage{static_cast<int>(Language::ZhHans)};
thread_local bool threadHasOverride = false;
thread_local Language threadLanguage = Language::ZhHans;

std::array<const Catalog*, kLanguageCount> testCatalogs{};

const Catalog* catalogOf(Language language) {
  const auto index = static_cast<std::size_t>(language);
  if (testCatalogs[index] != nullptr) return testCatalogs[index];
  switch (language) {
    case Language::ZhHant: return &generated::kCatalogZhHant;
    case Language::En: return &generated::kCatalogEn;
    case Language::Ja: return &generated::kCatalogJa;
    case Language::Ko: return &generated::kCatalogKo;
    case Language::De: return &generated::kCatalogDe;
    case Language::Fr: return &generated::kCatalogFr;
    case Language::Ru: return &generated::kCatalogRu;
    case Language::ZhHans: return nullptr;
  }
  return nullptr;
}

/** 在语言包里按键查找，找不到返回空指针。 */
const char* find(Language language, const char* key) {
  const Catalog* catalog = catalogOf(language);
  if (catalog == nullptr || catalog->count == 0) return nullptr;
  const CatalogEntry* begin = catalog->entries;
  const CatalogEntry* end = begin + catalog->count;
  const CatalogEntry* it = std::lower_bound(begin, end, key, [](const CatalogEntry& entry, const char* wanted) { return std::strcmp(entry.key, wanted) < 0; });
  if (it == end || std::strcmp(it->key, key) != 0) return nullptr;
  return it->value;
}

/** 按回退规则找译文：本语言，其次（繁体中文以外）英语。 */
const char* findWithFallback(Language language, const char* key) {
  if (language == Language::ZhHans) return nullptr;
  if (const char* value = find(language, key)) return value;
  if (language != Language::ZhHant && language != Language::En) return find(Language::En, key);
  return nullptr;
}

std::string lowered(std::string_view text) {
  std::string result(text);
  for (char& c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return result;
}

/** 把标签按 - 或 _ 拆开，全部转小写。 */
std::vector<std::string> splitTag(std::string_view tag) {
  std::vector<std::string> parts;
  std::string current;
  for (const char c : lowered(tag)) {
    if (c == '-' || c == '_') {
      parts.push_back(current);
      current.clear();
    } else {
      current += c;
    }
  }
  parts.push_back(current);
  return parts;
}

/** 标签有对应的支持语言时返回 true。 */
bool tryMatch(std::string_view tag, Language& result) {
  const std::vector<std::string> parts = splitTag(tag);
  const std::string& primary = parts[0];
  if (primary == "zh") {
    result = Language::ZhHans;
    for (std::size_t i = 1; i < parts.size(); ++i) {
      if (parts[i] == "hant" || parts[i] == "tw" || parts[i] == "hk" || parts[i] == "mo") result = Language::ZhHant;
      if (parts[i] == "hans") {
        result = Language::ZhHans;
        break;
      }
    }
    return true;
  }
  if (primary == "en") result = Language::En;
  else if (primary == "ja") result = Language::Ja;
  else if (primary == "ko") result = Language::Ko;
  else if (primary == "de") result = Language::De;
  else if (primary == "fr") result = Language::Fr;
  else if (primary == "ru") result = Language::Ru;
  else return false;
  return true;
}

}  // namespace

const std::array<LanguageInfo, kLanguageCount>& languages() {
  static const std::array<LanguageInfo, kLanguageCount> all = {{
      {Language::ZhHans, "zh-Hans", tr("简体中文")},
      {Language::ZhHant, "zh-Hant", tr("繁體中文")},
      {Language::En, "en", "English"},
      {Language::Ja, "ja", tr("日本語")},
      {Language::Ko, "ko", "한국어"},
      {Language::De, "de", "Deutsch"},
      {Language::Fr, "fr", "Français"},
      {Language::Ru, "ru", "Русский"},
  }};
  return all;
}

const char* tagOf(Language language) { return languages()[static_cast<std::size_t>(language)].tag; }

bool languageFromTag(std::string_view tag, Language& result) {
  for (const LanguageInfo& info : languages()) {
    if (tag == info.tag) {
      result = info.id;
      return true;
    }
  }
  return false;
}

Language matchLanguage(std::string_view systemTag) {
  Language result = Language::En;
  return tryMatch(systemTag, result) ? result : Language::En;
}

Language matchLanguage(const std::vector<std::string>& preferredTags) {
  for (const std::string& tag : preferredTags) {
    Language result = Language::En;
    if (tryMatch(tag, result)) return result;
  }
  return Language::En;
}

Language language() { return threadHasOverride ? threadLanguage : static_cast<Language>(processLanguage.load()); }

void setLanguage(Language language) { processLanguage.store(static_cast<int>(language)); }

ScopedLanguage::ScopedLanguage(Language language) : hadOverride_(threadHasOverride), previous_(threadLanguage) {
  threadHasOverride = true;
  threadLanguage = language;
}

ScopedLanguage::~ScopedLanguage() {
  threadHasOverride = hadOverride_;
  threadLanguage = previous_;
}

const char* tr(const char* source) {
  const char* value = findWithFallback(language(), source);
  return value != nullptr ? value : source;
}

std::string format(std::string_view text, std::initializer_list<Argument> arguments) {
  std::string result;
  result.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '{') {
      const std::size_t close = text.find('}', i + 1);
      if (close != std::string_view::npos) {
        const std::string_view name = text.substr(i + 1, close - i - 1);
        const auto found = std::find_if(arguments.begin(), arguments.end(), [&](const Argument& argument) { return argument.name == name; });
        if (found != arguments.end()) {
          result += found->value;
          i = close + 1;
          continue;
        }
      }
    }
    result += text[i++];
  }
  return result;
}

std::string trf(const char* source, std::initializer_list<Argument> arguments) { return format(tr(source), arguments); }

const char* pluralCategory(Language language, long long count) {
  const long long n = count < 0 ? -count : count;
  switch (language) {
    case Language::En:
    case Language::De: return n == 1 ? "one" : "other";
    case Language::Fr: return n == 0 || n == 1 ? "one" : "other";
    case Language::Ru: {
      const long long last = n % 10;
      const long long lastTwo = n % 100;
      if (last == 1 && lastTwo != 11) return "one";
      if (last >= 2 && last <= 4 && (lastTwo < 12 || lastTwo > 14)) return "few";
      return "many";
    }
    case Language::ZhHans:
    case Language::ZhHant:
    case Language::Ja:
    case Language::Ko: return "other";
  }
  return "other";
}

std::string trn(const char* source, long long count, std::initializer_list<Argument> arguments) {
  const Language current = language();
  const std::string category = pluralCategory(current, count);
  const std::string specificKey = std::string(source) + kPluralSeparator + category;
  const std::string otherKey = std::string(source) + kPluralSeparator + "other";
  const char* value = findWithFallback(current, specificKey.c_str());
  if (value == nullptr) value = findWithFallback(current, otherKey.c_str());
  if (value == nullptr) value = findWithFallback(current, source);
  if (value == nullptr) value = source;
  std::vector<Argument> all(arguments.begin(), arguments.end());
  all.emplace_back("count", count);
  // format 只接受初始化列表，所以把参数逐个替换
  std::string text = value;
  for (const Argument& argument : all) text = format(text, {argument});
  return text;
}

void useCatalogForTesting(Language language, const Catalog* catalog) { testCatalogs[static_cast<std::size_t>(language)] = catalog; }

}  // namespace ember::i18n
