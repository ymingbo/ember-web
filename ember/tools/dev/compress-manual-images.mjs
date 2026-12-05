/*
 * ------------------------------------------------------------------------
 * 名称：compress-manual-images.mjs
 * 说明：压缩使用手册的界面截图（help/manual/img/）：过宽的 PNG 最近邻缩到宽 640 并 256 色调色板量化，
 *       再按 CROPS 裁掉整窗截图里无关的黑屏区域（只留菜单、面板、提示框等主体），最后转 WebP 无损并删掉 PNG。
 *       截图要嵌进可执行文件，体积要小；WebP 无损比 PNG 小一半以上且像素完全不变。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-29
 * 备注：用 FFmpeg（scale/palettegen/paletteuse/crop + libwebp 无损）；FFmpeg 路径取环境变量 FFMPEG_PATH，缺省找 PATH 里的 ffmpeg。
 *       重新截图（PNG）后运行一次：node tools/dev/compress-manual-images.mjs；已是 .webp 的不再处理。
 *       手册与首页组件引用 .webp；新增整窗截图若需裁剪，在 CROPS 里登记文件名与区域（宽 640 图上的像素）。
 * ------------------------------------------------------------------------
 */

import { execFileSync } from 'node:child_process';
import { readdirSync, statSync, unlinkSync } from 'node:fs';
import { join, resolve, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..');
const IMG = join(root, 'help', 'manual', 'img');
const ffmpeg = process.env.FFMPEG_PATH ?? 'ffmpeg';
/** 目标宽度：显示宽 320 的 2 倍。 */
const WIDTH = 640;

/** 整窗截图的裁剪区域（宽 640 图上的像素）：只留主体，去掉黑屏与无关边栏。 */
const CROPS = {
  'menu-file.png': [0, 0, 370, 235],
  'menu-settings.png': [180, 0, 310, 320],
  'panel-run.png': [0, 487, 640, 121],
  'panel-devices.png': [0, 418, 640, 190],
  'keyboard-exclusive.png': [280, 445, 360, 120],
  'tape-timeline.png': [0, 383, 640, 145]
};

const files = readdirSync(IMG).filter((f) => f.endsWith('.png'));
if (files.length === 0) console.log('没有待压缩的 PNG（manual/img 里已是 WebP）。');
let before = 0;
let after = 0;
for (const file of files) {
  const src = join(IMG, file);
  const pal = join(IMG, '_palette.png');
  const quantized = join(IMG, '_quantized.png');
  const dst = join(IMG, file.replace(/\.png$/, '.webp'));
  const sizeBefore = statSync(src).size;
  // 过宽的最近邻缩到 640（不引入新颜色），再 256 色量化
  execFileSync(ffmpeg, ['-hide_banner', '-loglevel', 'error', '-y', '-i', src, '-vf', `scale='min(${WIDTH},iw)':-2:flags=neighbor,palettegen=max_colors=256:stats_mode=diff`, pal]);
  execFileSync(ffmpeg, ['-hide_banner', '-loglevel', 'error', '-y', '-i', src, '-i', pal, '-lavfi', `scale='min(${WIDTH},iw)':-2:flags=neighbor[x];[x][1:v]paletteuse=dither=none`, quantized]);
  // 裁剪主体后转 WebP 无损
  const crop = CROPS[file];
  const args = ['-hide_banner', '-loglevel', 'error', '-y', '-i', quantized];
  if (crop) args.push('-vf', `crop=${crop[2]}:${crop[3]}:${crop[0]}:${crop[1]}`);
  args.push('-c:v', 'libwebp', '-lossless', '1', '-compression_level', '6', dst);
  execFileSync(ffmpeg, args);
  const sizeAfter = statSync(dst).size;
  unlinkSync(src);
  unlinkSync(pal);
  unlinkSync(quantized);
  before += sizeBefore;
  after += sizeAfter;
  console.log(`${file} -> ${file.replace(/\.png$/, '.webp')}: ${sizeBefore} -> ${sizeAfter} (${Math.round((sizeAfter / sizeBefore) * 100)}%)`);
}
if (files.length > 0) console.log(`合计: ${before} -> ${after} 字节（${Math.round((after / before) * 100)}%）`);