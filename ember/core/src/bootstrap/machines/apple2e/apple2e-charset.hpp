/*
 * ------------------------------------------------------------------------
 * 名称：apple2e-charset.hpp
 * 说明：苹果 IIe（未增强）与苹果 IIe（增强版）的字符发生器数据声明：文本屏的字符按这份字模画。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：数据在 apple2e-charset.cpp，由 tools/dev/gen-apple2e-charset.mjs 生成，不手改；
 *       每个机型 2 套字符集 × 256 个字符码，每个字符 8 行，每行的低 7 位是点阵（位 0 在最左，1 为亮点），
 *       下标是（集号 × 256 + 字符码）× 8 + 行：集 0 是主字符集（$00-$3F 反相、$40-$7F 闪烁、$80 以上正常），
 *       集 1 是备用字符集（增强版的 $40-$5F 是 MouseText，未增强版是反相大写字母）；
 *       反相已含在字模里，闪烁字符的字模是反相的，视频生成器在闪烁周期里把它整个取反。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace ember::bootstrap::apple2e_charset {

/** 字符发生器的大小：2 套字符集，每套 256 个字符码，每个字符 8 行。 */
inline constexpr std::size_t CHARSET_SIZE = 2 * 256 * 8;

extern const std::array<std::uint8_t, CHARSET_SIZE> ORIGINAL_CHARSET;
extern const std::array<std::uint8_t, CHARSET_SIZE> ENHANCED_CHARSET;

}  // namespace ember::bootstrap::apple2e_charset
