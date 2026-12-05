// 生成中华学习机的文本屏字符发生器数据：node gen-cec1-charset.mjs <U13 文件> <输出目录>
// 输入是显示码 ROM U13（2732，4KB）的原始内容：前 1KB 是 128 个字模，每个 8 行，每行的低 7 位是点阵，位 0 在最左，
// 下标是字模号 × 8 + 行，字模号：显示字节在 $80 以上取低 7 位，在 $80 以下取低 6 位；后面是同一批字模的反相与图形转换用的数据，不取。
import fs from 'node:fs';
import path from 'node:path';

const [u13Path, outDir] = process.argv.slice(2);
if (!u13Path || !outDir) {
  console.error('用法：node gen-cec1-charset.mjs <U13 文件> <输出目录>');
  process.exit(1);
}

const CHIP_SIZE = 4096;
const CHARSET_SIZE = 1024;
const u13 = fs.readFileSync(u13Path);
if (u13.length !== CHIP_SIZE) {
  console.error(`U13 的大小应为 ${CHIP_SIZE} 字节，实际 ${u13.length}`);
  process.exit(1);
}

const lines = [];
for (let offset = 0; offset < CHARSET_SIZE; offset += 16) {
  lines.push('    ' + Array.from(u13.subarray(offset, offset + 16), (value) => `0x${value.toString(16).padStart(2, '0')}`).join(', ') + ',');
}

const header = `/*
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
inline constexpr std::size_t CHARSET_SIZE = ${CHARSET_SIZE};

extern const std::array<std::uint8_t, CHARSET_SIZE> TEXT_CHARSET;

}  // namespace ember::bootstrap::cec1_charset
`;

const source = `/*
 * ------------------------------------------------------------------------
 * 名称：cec1-charset.cpp
 * 说明：中华学习机 CEC-I 的内置文本屏字符发生器数据（显示码 ROM U13 的前 1KB）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-02
 * 备注：由 tools/dev/gen-cec1-charset.mjs 生成，不手改，布局见 cec1-charset.hpp。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/cec1/cec1-charset.hpp"

namespace ember::bootstrap::cec1_charset {

const std::array<std::uint8_t, CHARSET_SIZE> TEXT_CHARSET = {
${lines.join('\n')}
};

}  // namespace ember::bootstrap::cec1_charset
`;
fs.writeFileSync(path.join(outDir, 'cec1-charset.hpp'), header);
fs.writeFileSync(path.join(outDir, 'cec1-charset.cpp'), source);
console.log('已写入', outDir);
