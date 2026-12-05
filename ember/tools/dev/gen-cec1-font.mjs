// 生成中华学习机的内置汉字字库：node gen-cec1-font.mjs <U33 文件> <U34 文件> <输出目录>
// 输入是两块字库芯片（各 128KB）的原始内容：字模 N 占 32 字节，芯片地址是 N × 16 + 行号，
// U33 给每行的左半、U34 给右半，芯片里的字节位序与 CPU 读到的相反（位 7 在最左）。
// 输出的数组是汉字程序经 $4000-$7FFF 读到的内容：下标 N × 32 + 行号 × 2 是左半、+ 1 是右半，字节的位 0 在最左。
// 字模序号 N：ASCII 码（$20-$7E）；N = 256 + 94 × 区序号 + 位 - 1，区 1 到 9 的区序号是 0 到 8，区 16 到 87 的是 9 到 80。
import fs from 'node:fs';
import path from 'node:path';

const [u33Path, u34Path, outDir] = process.argv.slice(2);
if (!u33Path || !u34Path || !outDir) {
  console.error('用法：node gen-cec1-font.mjs <U33 文件> <U34 文件> <输出目录>');
  process.exit(1);
}

const CHIP_SIZE = 128 * 1024;
const GLYPH_BYTES = 32;
const ROW_COUNT = 16;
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

const font = new Uint8Array(CHIP_SIZE * 2);
for (let index = 0; index < CHIP_SIZE / ROW_COUNT; index += 1) {
  for (let row = 0; row < ROW_COUNT; row += 1) {
    font[index * GLYPH_BYTES + row * 2] = reverseBits(u33[index * ROW_COUNT + row]);
    font[index * GLYPH_BYTES + row * 2 + 1] = reverseBits(u34[index * ROW_COUNT + row]);
  }
}

const header = `/*
 * ------------------------------------------------------------------------
 * 名称：cec1-font.hpp
 * 说明：中华学习机 CEC-I 的内置汉字字库声明：没有接 U33、U34 字库芯片时汉字程序读这份字模。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：数据在 cec1-font.cpp，由 tools/dev/gen-cec1-font.mjs 从 U33、U34 两块字库芯片的内容生成，不手改；
 *       布局与汉字程序的寻址一致：字模序号 N 占 32 字节（16 行，每行左半、右半各一个字节，
 *       字节的位 0 在最左），序号 N 为 ASCII 码（$20-$7E），或 256 + 94 × 区序号 + 位 - 1
 *       （区 1 到 9 的区序号是 0 到 8，区 16 到 87 的是 9 到 80）；ASCII 只用左半；
 *       数组下标是 N × 32 + 字节号，就是汉字程序经 $4000-$7FFF 读到的内容
 *       （位序已是 CPU 看到的）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace ember::bootstrap::cec1_font {

/** 字库的大小：16 个 16K 的页。 */
inline constexpr std::size_t FONT_SIZE = 256 * 1024;

extern const std::array<std::uint8_t, FONT_SIZE> HANZI_FONT;

}  // namespace ember::bootstrap::cec1_font
`;

const lines = [];
for (let offset = 0; offset < font.length; offset += 32) {
  lines.push('    ' + Array.from(font.subarray(offset, offset + 32), (value) => `0x${value.toString(16).padStart(2, '0')}`).join(', ') + ',');
}
const source = `/*
 * ------------------------------------------------------------------------
 * 名称：cec1-font.cpp
 * 说明：中华学习机 CEC-I 的内置汉字字库数据（U33、U34 两块字库芯片的内容）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：由 tools/dev/gen-cec1-font.mjs 生成，不手改，布局见 cec1-font.hpp。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/cec1/cec1-font.hpp"

namespace ember::bootstrap::cec1_font {

const std::array<std::uint8_t, FONT_SIZE> HANZI_FONT = {
${lines.join('\n')}
};

}  // namespace ember::bootstrap::cec1_font
`;
fs.writeFileSync(path.join(outDir, 'cec1-font.hpp'), header);
fs.writeFileSync(path.join(outDir, 'cec1-font.cpp'), source);
console.log('已写入', outDir);
