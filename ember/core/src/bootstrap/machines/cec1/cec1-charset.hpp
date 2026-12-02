/*
 * ------------------------------------------------------------------------
 * 名称：cec1-charset.hpp
 * 说明：中华学习机 CEC-I 的内置文本屏字符发生器声明：文本屏的字符按这份字模画。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-02
 * 备注：数据在 cec1-charset.cpp，由 tools/dev/gen-cec1-charset.mjs 从显示码 ROM U13 的内容生成，不手改；
 *       128 个字模，每个 8 行，每行的低 7 位是点阵（位 0 在最左，1 为亮点），
 *       下标是字模号 × 8 + 行，字模号：显示字节在 $80 以上取低 7 位，在 $80 以下取低 6 位。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace ember::bootstrap::cec1_charset {

/** 字模表的大小：128 个字模，每个 8 行。 */
inline constexpr std::size_t CHARSET_SIZE = 1024;

extern const std::array<std::uint8_t, CHARSET_SIZE> TEXT_CHARSET;

}  // namespace ember::bootstrap::cec1_charset
