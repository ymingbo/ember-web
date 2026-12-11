/*
 * ------------------------------------------------------------------------
 * 名称：i18n.hpp
 * 说明：多语言：界面语言、语言匹配、取译文、占位符替换与复数。核心与外壳共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：以简体中文原文为键：tr("原文") 在简体中文下直接返回原文，其他语言查构建时编进程序的语言包，
 *       缺译文时繁体中文退回原文，其他语言先退回英语再退回原文；语言包源文件在 ember/locales，
 *       由 tools/i18n/i18n-gen.mjs 生成 generated/catalog-*.cpp；占位符写成 {名称}，复数用 trn。
 *       当前语言是进程范围的，
 *       可以在一个线程里用 ScopedLanguage 临时换成另一种（调试服务的请求固定用英语）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace ember::i18n {

/** 支持的界面语言；简体中文是原文的语言，其余的译文来自语言包。 */
enum class Language { ZhHans, ZhHant, En, Ja, Ko, De, Fr, Ru };

/** 支持的语言数量。 */
inline constexpr std::size_t kLanguageCount = 8;

/** 一种语言的信息。 */
struct LanguageInfo {
  Language id;
  /** 语言标签，如 zh-Hans、en，保存与交换都用它。 */
  const char* tag;
  /** 用这种语言自己写的名称，语言菜单里显示。 */
  const char* nativeName;
};

/** 全部支持的语言，按语言菜单里的顺序。 */
const std::array<LanguageInfo, kLanguageCount>& languages();

/** 语言的标签。 */
const char* tagOf(Language language);

/**
 * 把保存的语言标签还原成语言。
 * @param tag 完全等于某个支持的标签（zh-Hans、zh-Hant、en、ja、ko、de、fr、ru）。
 * @param result 找到时写入语言。
 * @return 是否找到。
 */
bool languageFromTag(std::string_view tag, Language& result);

/**
 * 把系统给出的任意语言标签（zh-TW、zh-Hant-HK、ja-JP、en-US、pt-BR……）匹配到支持的语言。
 * 中文按地区与文字区分：台湾、香港、澳门与 Hant 是繁体中文，
 * 其余是简体中文；没有对应语言的返回英语。
 */
Language matchLanguage(std::string_view systemTag);

/** 按系统的首选语言列表（从前往后）匹配：第一个有对应语言的生效，都没有对应的返回英语。 */
Language matchLanguage(const std::vector<std::string>& preferredTags);

/** 当前语言：本线程有临时语言时是临时语言，否则是进程的语言；默认简体中文。 */
Language language();

/** 设置进程的语言。 */
void setLanguage(Language language);

/** 在对象存活期间让本线程使用另一种语言，销毁时恢复。 */
class ScopedLanguage {
 public:
  explicit ScopedLanguage(Language language);
  ~ScopedLanguage();
  ScopedLanguage(const ScopedLanguage&) = delete;
  ScopedLanguage& operator=(const ScopedLanguage&) = delete;

 private:
  bool hadOverride_;
  Language previous_;
};

/** 占位符的一个取值：名称与文字，数字自动转成文字。 */
struct Argument {
  std::string_view name;
  std::string value;

  Argument(std::string_view argumentName, std::string text) : name(argumentName), value(std::move(text)) {}
  Argument(std::string_view argumentName, const char* text) : name(argumentName), value(text) {}
  Argument(std::string_view argumentName, std::string_view text) : name(argumentName), value(text) {}
  template <typename Number, typename = std::enable_if_t<std::is_arithmetic_v<Number>>>
  Argument(std::string_view argumentName, Number number) : name(argumentName), value(std::to_string(number)) {}
};

/**
 * 取原文在当前语言的译文；没有译文时按回退规则取（见文件头），最后是原文本身。
 * 返回的指针指向程序里的静态数据，不会失效。
 */
const char* tr(const char* source);

/** 只登记原文、不翻译：用在表格、常量里，显示时再对取出的文字调用 tr。 */
constexpr const char* trNoop(const char* source) { return source; }

/** 把文字里的 {名称} 换成对应的取值，没有对应取值的占位符原样保留。 */
std::string format(std::string_view text, std::initializer_list<Argument> arguments);

/** 取译文再替换占位符。 */
std::string trf(const char* source, std::initializer_list<Argument> arguments);

/**
 * 取带数量的译文：按当前语言的复数规则选形式，并自动提供占位符 {count}。
 * 简体中文、日语、韩语只有一种形式，其他语言的译文按 one、few、many、other 分别写。
 */
std::string trn(const char* source, long long count, std::initializer_list<Argument> arguments = {});

/** 复数类别：当前语言下数量 count 属于哪一类，返回 one、few、many 或 other。 */
const char* pluralCategory(Language language, long long count);

/** 一条译文：键与值；复数形式的键是“原文\037类别”。 */
struct CatalogEntry {
  const char* key;
  const char* value;
};

/** 一种语言的语言包：按键的字节顺序排序的条目。 */
struct Catalog {
  const CatalogEntry* entries;
  std::size_t count;
};

/** 测试用：替换某种语言的语言包，传空指针恢复编进程序的语言包。 */
void useCatalogForTesting(Language language, const Catalog* catalog);

}  // namespace ember::i18n
