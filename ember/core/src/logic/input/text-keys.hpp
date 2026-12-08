/*
 * ------------------------------------------------------------------------
 * 名称：text-keys.hpp
 * 说明：把一段文字换算成要依次按下的键：按美式键盘的物理键位，
 *       一个字符对应一个键（大写与符号带 Shift）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：纯函数，不碰主机。字母、数字、空格与英文标点以外的字符不能输入，只计数不输出；
 *       换行（含 \r\n）是一次回车，Tab 是 Tab 键。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ember::logic::input {

/** 敲出一个字符要按的键。 */
struct TypedKey {
  /** 物理键位，取 KeyboardEvent.code，如 KeyA、Digit1、Quote。 */
  std::string code;
  /** 是否要同时按住 Shift。 */
  bool shift{false};
};

/** 一段文字换算出的按键序列。 */
struct TypingPlan {
  /** 要依次敲的键，一个键对应一个字符。 */
  std::vector<TypedKey> keys;
  /** 不能输入而跳过的字符数（按 Unicode 字符计）。 */
  std::size_t skipped{0};
};

/** 把 UTF-8 文字换算成按键序列。 */
[[nodiscard]] TypingPlan planTyping(std::string_view utf8);

}  // namespace ember::logic::input
