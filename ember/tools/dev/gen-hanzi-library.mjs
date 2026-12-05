// 生成中华学习机汉卡（128K）的字库数据：
//   node gen-hanzi-library.mjs <U33 文件> <U34 文件> <输出目录>
// 字库是 GB2312 一级汉字（16 到 55 区，每区 94 个，共 3755 个）按区位顺序存放，
// 每区占 100 个槽：槽号 = (区号 - 16) × 100 + (位号 - 1)，每个槽 32 字节，
// 槽 4000 以后没有内容。依据：对 DBASEMSG.COM 里汉化提示的 153 个汉字码，
// 124 个与这条规律完全吻合，不吻合的是当初按语义猜错的字。
// 汉字码是两个字节：E = 第 1 字节（$80-$9F），D = 第 2 字节，
// 槽号 = 组 × 512 + 段 × 128 + 行 × 4 + 序，组 = (E & $1F) >> 2，段 = (E & $1F) & 3，
// 行 = D & $1F，序 = (D >> 5) & 3。
// 字模取自 U33、U34 两块字库芯片（GB2312 点阵，布局与 gen-cec1-font.mjs 相同）。
// 字模记录是列优先：每列 2 个字节，先上半 8 行、再下半 8 行，位 0 是最上一行；
// 画字例程跳过记录前 2 字节再取 30 字节，所以记录第 c + 1 列放字模第 c 列，
// 记录第 0 列留空。
import fs from 'node:fs';
import path from 'node:path';

const [u33Path, u34Path, outDir] = process.argv.slice(2);
if (!u33Path || !u34Path || !outDir) {
  console.error('用法：node gen-hanzi-library.mjs <U33 文件> <U34 文件> <输出目录>');
  process.exit(1);
}

const CHIP_SIZE = 128 * 1024;
const GLYPH_BYTES = 32;
const ROW_COUNT = 16;
const FIRST_ZONE = 16;
const LAST_ZONE = 55;
const SLOTS_PER_ZONE = 100;
const CHARS_PER_ZONE = 94;
const SLOT_COUNT = (LAST_ZONE - FIRST_ZONE + 1) * SLOTS_PER_ZONE;
const u33 = fs.readFileSync(u33Path);
const u34 = fs.readFileSync(u34Path);
for (const [name, chip] of [['U33', u33], ['U34', u34]]) {
  if (chip.length !== CHIP_SIZE) {
    console.error(`${name} 的大小应为 ${CHIP_SIZE} 字节，实际 ${chip.length}`);
    process.exit(1);
  }
}

const reverseBits = (value) => {
  let result = 0;
  for (let bit = 0; bit < 8; bit += 1) if ((value >> bit) & 1) result |= 0x80 >> bit;
  return result;
};

/** 取字模第 row 行的 16 个点（位 0 在最左，先左半后右半）。 */
const glyphRow = (index, row) => {
  const left = reverseBits(u33[index * ROW_COUNT + row]);
  const right = reverseBits(u34[index * ROW_COUNT + row]);
  return left | (right << 8);
};

const library = new Uint8Array(SLOT_COUNT * GLYPH_BYTES);
for (let zone = FIRST_ZONE; zone <= LAST_ZONE; zone += 1) {
  for (let position = 1; position <= CHARS_PER_ZONE; position += 1) {
    // 字模序号：256 + 94 × 区序号 + 位 - 1，16 到 87 区的区序号是 9 到 80
    const index = 256 + CHARS_PER_ZONE * (zone - 7) + position - 1;
    const slot = (zone - FIRST_ZONE) * SLOTS_PER_ZONE + position - 1;
    const base = slot * GLYPH_BYTES;
    for (let column = 0; column < 15; column += 1) {
      let top = 0;
      let bottom = 0;
      for (let row = 0; row < 8; row += 1) {
        if ((glyphRow(index, row) >> column) & 1) top |= 1 << row;
        if ((glyphRow(index, row + 8) >> column) & 1) bottom |= 1 << row;
      }
      library[base + (column + 1) * 2] = top;
      library[base + (column + 1) * 2 + 1] = bottom;
    }
  }
}

const header = `/*
 * ------------------------------------------------------------------------
 * 名称：hanzi-library.hpp
 * 说明：中华学习机汉卡（槽 4 的 128K 字库卡）的字库：GB2312 一级汉字的字模。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-03
 * 备注：数据在 hanzi-library.cpp，由 tools/dev/gen-hanzi-library.mjs 从 U33、U34
 *       字库芯片生成，不手改。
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
inline constexpr std::size_t GLYPH_BYTES = ${GLYPH_BYTES};
/** 字库占的槽数：从 16 区起 40 个区，每区 100 个槽。 */
inline constexpr std::size_t SLOT_COUNT = ${SLOT_COUNT};

extern const std::array<std::uint8_t, SLOT_COUNT * GLYPH_BYTES> LIBRARY;

}  // namespace ember::bootstrap::hanzi_library
`;

const lines = [];
for (let offset = 0; offset < library.length; offset += GLYPH_BYTES) {
  lines.push('    ' + Array.from(library.subarray(offset, offset + GLYPH_BYTES), (value) => `0x${value.toString(16).padStart(2, '0')}`).join(', ') + ',');
}
const source = `/*
 * ------------------------------------------------------------------------
 * 名称：hanzi-library.cpp
 * 说明：中华学习机汉卡的字库数据（GB2312 一级汉字的字模，共 ${SLOT_COUNT} 个槽）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-03
 * 备注：由 tools/dev/gen-hanzi-library.mjs 生成，不手改。
 * ------------------------------------------------------------------------
 */

#include "hanzi-library.hpp"

namespace ember::bootstrap::hanzi_library {

const std::array<std::uint8_t, SLOT_COUNT * GLYPH_BYTES> LIBRARY{{
${lines.join('\n')}
}};

}  // namespace ember::bootstrap::hanzi_library
`;

fs.mkdirSync(outDir, { recursive: true });
fs.writeFileSync(path.join(outDir, 'hanzi-library.hpp'), header);
fs.writeFileSync(path.join(outDir, 'hanzi-library.cpp'), source);
console.log(`已生成 ${SLOT_COUNT} 个槽`);
