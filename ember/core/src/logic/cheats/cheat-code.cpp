/*
 * ------------------------------------------------------------------------
 * 名称：cheat-code.cpp
 * 说明：金手指码的解析，见 cheat-code.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/cheats/cheat-code.hpp"

#include <cstdint>

#include "logic/cheats/game-genie.hpp"

namespace ember::logic::cheats {

namespace api = contracts::cheats;

namespace {

/** 去掉首尾的空白。 */
std::string_view trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

/** 读十六进制数：可以带 $ 或 0x 前缀；digits 返回数字的个数；不合格时为空。 */
std::optional<std::uint32_t> parseHex(std::string_view text, std::size_t& digits) {
  text = trim(text);
  if (!text.empty() && text.front() == '$') {
    text.remove_prefix(1);
  } else if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    text.remove_prefix(2);
  }
  digits = text.size();
  if (text.empty() || text.size() > 8) return std::nullopt;
  std::uint32_t value = 0;
  for (const char c : text) {
    unsigned digit = 0;
    if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
    else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A' + 10);
    else return std::nullopt;
    value = (value << 4) | digit;
  }
  return value;
}

/** 解析“地址:值”与“地址?比较值:值”。 */
std::optional<api::DecodedCheatCode> parseRaw(std::string_view text) {
  const std::size_t colon = text.find(':');
  std::string_view left = text.substr(0, colon);
  const std::string_view right = text.substr(colon + 1);
  std::optional<std::string_view> compareText;
  if (const std::size_t question = left.find('?'); question != std::string_view::npos) {
    compareText = left.substr(question + 1);
    left = left.substr(0, question);
  }

  std::size_t digits = 0;
  const auto address = parseHex(left, digits);
  if (!address.has_value() || digits > 4 || *address > 0xFFFFU) return std::nullopt;
  const auto value = parseHex(right, digits);
  if (!value.has_value() || (digits != 2 && digits != 4 && digits != 8)) return std::nullopt;

  api::DecodedCheatCode decoded;
  decoded.address = static_cast<std::uint16_t>(*address);
  decoded.value = *value;
  decoded.width = static_cast<unsigned>(digits / 2);
  if (!compareText.has_value()) {
    decoded.kind = api::CheatKind::Freeze;
    return decoded;
  }
  // 补丁只改一个字节。
  if (decoded.width != 1) return std::nullopt;
  decoded.kind = api::CheatKind::Patch;
  if (!trim(*compareText).empty()) {
    const auto compare = parseHex(*compareText, digits);
    if (!compare.has_value() || digits > 2) return std::nullopt;
    decoded.compare = static_cast<std::uint8_t>(*compare);
  }
  return decoded;
}

}  // namespace

std::optional<api::DecodedCheatCode> parseCheatCode(std::string_view text) {
  text = trim(text);
  if (text.empty()) return std::nullopt;
  if (text.find(':') != std::string_view::npos) return parseRaw(text);
  return decodeGameGenie(text);
}

}  // namespace ember::logic::cheats
