/*
 * ------------------------------------------------------------------------
 * 名称：hanzi-library.hpp
 * 说明：中华学习机汉卡（槽 4 的 128K 内存卡，上电预装）的字库：GB2312 一级汉字的字模。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-03
 * 备注：数据在 hanzi-library.cpp，由 tools/dev/gen-hanzi-library.mjs 从 U33、U34 字库芯片生成，不手改。
 *       16 到 55 区共 3755 个字按区位顺序存放，每区占 100 个槽：
 *       槽号 = (区号 - 16) × 100 + (位号 - 1)，每个槽 32 字节，下标 = 槽号 × 32 + 字节号；
 *       记录是列优先点阵，细节见生成脚本。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace ember::bootstrap::hanzi_library {

/** 每个字模占的字节数。 */
inline constexpr std::size_t GLYPH_BYTES = 32;
/** 字库占的槽数：从 16 区起 40 个区，每区 100 个槽。 */
inline constexpr std::size_t SLOT_COUNT = 4000;

extern const std::array<std::uint8_t, SLOT_COUNT * GLYPH_BYTES> LIBRARY;

}  // namespace ember::bootstrap::hanzi_library
