/*
 * ------------------------------------------------------------------------
 * 名称：text-keys.cpp
 * 说明：文字换算成按键序列的实现，见 text-keys.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * ------------------------------------------------------------------------
 */

#include "logic/input/text-keys.hpp"

namespace ember::logic::input {

namespace {

/** 一个英文符号在美式键盘上的键位。 */
struct SymbolKey {
  char character;
  const char* code;
  bool shift;
};

constexpr SymbolKey kSymbols[] = {
    {' ', "Space", false},        {'-', "Minus", false},        {'=', "Equal", false},        {'[', "BracketLeft", false},
    {']', "BracketRight", false}, {'\\', "Backslash", false},   {';', "Semicolon", false},     {'\'', "Quote", false},
    {',', "Comma", false},        {'.', "Period", false},       {'/', "Slash", false},        {'`', "Backquote", false},
    {'_', "Minus", true},         {'+', "Equal", true},         {'{', "BracketLeft", true},   {'}', "BracketRight", true},
    {'|', "Backslash", true},     {':', "Semicolon", true},     {'"', "Quote", true},         {'<', "Comma", true},
    {'>', "Period", true},        {'?', "Slash", true},         {'~', "Backquote", true},     {'!', "Digit1", true},
    {'@', "Digit2", true},        {'#', "Digit3", true},        {'$', "Digit4", true},        {'%', "Digit5", true},
    {'^', "Digit6", true},        {'&', "Digit7", true},        {'*', "Digit8", true},        {'(', "Digit9", true},
    {')', "Digit0", true},
};

/** 一个 ASCII 字符对应的键；不能输入时返回 false。 */
bool keyOf(char c, TypedKey& key) {
  if (c >= 'a' && c <= 'z') {
    key = {std::string("Key") + static_cast<char>(c - 'a' + 'A'), false};
    return true;
  }
  if (c >= 'A' && c <= 'Z') {
    key = {std::string("Key") + c, true};
    return true;
  }
  if (c >= '0' && c <= '9') {
    key = {std::string("Digit") + c, false};
    return true;
  }
  for (const SymbolKey& symbol : kSymbols) {
    if (symbol.character == c) {
      key = {symbol.code, symbol.shift};
      return true;
    }
  }
  return false;
}

}  // namespace

TypingPlan planTyping(std::string_view utf8) {
  TypingPlan plan;
  for (std::size_t i = 0; i < utf8.size(); ++i) {
    const char c = utf8[i];
    if (c == '\r') {
      // \r\n 只算一次回车
      if (i + 1 < utf8.size() && utf8[i + 1] == '\n') continue;
      plan.keys.push_back({"Enter", false});
    } else if (c == '\n') {
      plan.keys.push_back({"Enter", false});
    } else if (c == '\t') {
      plan.keys.push_back({"Tab", false});
    } else if (static_cast<unsigned char>(c) >= 0x80) {
      // 多字节字符只在起始字节处计一次
      if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++plan.skipped;
    } else {
      TypedKey key;
      if (keyOf(c, key)) plan.keys.push_back(std::move(key));
      else ++plan.skipped;
    }
  }
  return plan;
}

}  // namespace ember::logic::input
