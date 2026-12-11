/*
 * ------------------------------------------------------------------------
 * 名称：cheat-list-text.cpp
 * 说明：金手指文本清单的解析，见 cheat-list-text.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/cheats/cheat-list-text.hpp"

#include <string>
#include <utility>

#include "logic/cheats/cheat-code.hpp"

namespace ember::logic::cheats {

namespace api = contracts::cheats;

namespace {

bool isBlank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

std::string_view trim(std::string_view text) {
  while (!text.empty() && isBlank(text.front())) text.remove_prefix(1);
  while (!text.empty() && isBlank(text.back())) text.remove_suffix(1);
  return text;
}

bool isComment(std::string_view line) { return line.starts_with("#") || line.starts_with(";") || line.starts_with("//"); }

}  // namespace

std::string_view limitCheatName(std::string_view name) {
  if (name.size() <= kCheatNameLimit) return name;
  std::size_t end = kCheatNameLimit;
  // 0b10xxxxxx 是 UTF-8 的后续字节，往前退到字符的开头。
  while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0U) == 0x80U) --end;
  return name.substr(0, end);
}

ParsedCheatList parseCheatList(std::string_view text) {
  ParsedCheatList parsed;
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
  while (!text.empty()) {
    const std::size_t newline = text.find('\n');
    const std::string_view line = trim(text.substr(0, newline));
    text = newline == std::string_view::npos ? std::string_view{} : text.substr(newline + 1);
    if (line.empty() || isComment(line)) continue;

    std::size_t split = 0;
    while (split < line.size() && !isBlank(line[split])) ++split;
    const std::string_view code = line.substr(0, split);
    const auto decoded = parseCheatCode(code);
    if (!decoded.has_value()) {
      ++parsed.invalid;
      continue;
    }
    api::CheatSpec spec;
    spec.kind = decoded->kind;
    spec.address = decoded->address;
    spec.value = decoded->value;
    spec.width = decoded->width;
    spec.compare = decoded->compare;
    spec.code = std::string(code);
    spec.name = std::string(limitCheatName(trim(line.substr(split))));
    parsed.specs.push_back(std::move(spec));
  }
  return parsed;
}

}  // namespace ember::logic::cheats
