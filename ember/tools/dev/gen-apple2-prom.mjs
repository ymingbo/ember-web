/*
 * ------------------------------------------------------------------------
 * 名称：gen-apple2-prom.mjs
 * 说明：从 Disk II 接口卡的引导 PROM 生成内置的引导程序源文件：node gen-apple2-prom.mjs
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-29
 * 备注：输入是 reference/study_roms/apple2/Disk2_13Sector.rom 与 Disk2_16Sector.rom
 *       （各 256 字节，装在接口卡上、CPU 地址 $C600-$C6FF）；
 *       输出写入 core/src/bootstrap/machines/apple2/apple2-prom.cpp。
 * ------------------------------------------------------------------------
 */
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const romDir = path.resolve(here, '../../../reference/study_roms/apple2');

const read = (name) => {
  const rom = fs.readFileSync(path.join(romDir, name));
  if (rom.length !== 256) throw new Error(`${name} 的大小不对`);
  return rom;
};

const arraySource = (rom) => {
  const rows = [];
  for (let offset = 0; offset < rom.length; offset += 8) {
    const hex = Array.from(rom.subarray(offset, offset + 8), (byte) => `0x${byte.toString(16).toUpperCase().padStart(2, '0')}`).join(', ');
    rows.push(`    ${hex},  // $C6${offset.toString(16).toUpperCase().padStart(2, '0')}`);
  }
  return rows.join('\n');
};

const source = `/*
 * ------------------------------------------------------------------------
 * 名称：apple2-prom.cpp
 * 说明：Disk II 接口卡的引导 PROM 数据：13 扇区与 16 扇区各 256 字节。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-29
 * 备注：由 tools/dev/gen-apple2-prom.mjs 生成，不手改；原件在 reference/study_roms/apple2。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/apple2/apple2-prom.hpp"

namespace ember::bootstrap::apple2_prom {

const std::array<std::uint8_t, PROM_SIZE> BOOT_13 = {
${arraySource(read('Disk2_13Sector.rom'))}
};

const std::array<std::uint8_t, PROM_SIZE> BOOT_16 = {
${arraySource(read('Disk2_16Sector.rom'))}
};

}  // namespace ember::bootstrap::apple2_prom
`;

const target = path.resolve(here, '../../core/src/bootstrap/machines/apple2/apple2-prom.cpp');
fs.mkdirSync(path.dirname(target), { recursive: true });
fs.writeFileSync(target, source, 'utf8');
console.log(`已写入 ${target}`);