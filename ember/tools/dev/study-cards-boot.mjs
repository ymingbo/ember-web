// ------------------------------------------------------------------------
// 名称：study-cards-boot.mjs
// 说明：学习卡开机检查：对目录下的全部 NES 文件逐个载入、运行、
//       取画面并判定是否进入开机画面，结果写入 JSON，并把全部画面拼成一张汇总图。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：用法见 USAGE；--frames、--thumb、
//       --columns 与 --slice 的两个数都要是正整数（--slice 的起点可以是 0），否则打印用法后退出；
//       默认检查 reference/study_roms/其他学习机 目录（含子目录）下的全部 NES 文件，
//       输出到 build/ember/study-cards；
//       插件来自开发目录（默认 ember/plugins，经首选项 mappers.developmentDirectory 指定，
//       优先于预装的同标识插件），改了插件不用重新打包；
//       判定：画面至少有两种颜色，且最常见颜色之外的像素不少于 200 个（全黑、
//       全白、单色，以及只有一个光标的空画面都算失败；只有几行字的画面算通过）；
//       启动的是发布配置的 ember-win32.exe（先 npm run win32:build），
//       调试客户端在 vscode/out（先在 vscode 目录 npm run build）；
//       调试端口用 --port（默认 5811），连接令牌每次随机生成；
//       只结束本脚本启动的进程（按 PID）。
// ------------------------------------------------------------------------

import { randomBytes } from 'node:crypto';
import { createRequire } from 'node:module';
import { existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { deflateSync } from 'node:zlib';

import { parseArguments, removeUserData, sleep, startApp } from './win32-dev-support.mjs';

const require = createRequire(import.meta.url);
const projectRoot = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..');
const repositoryRoot = resolve(projectRoot, '..');
const clientOut = join(repositoryRoot, 'vscode', 'out');

const USAGE = '用法：node study-cards-boot.mjs [--dir=目录] [--frames=600] [--only=文件名片段] [--out=输出目录] [--no-sheet] [--full] [--thumb=缩小倍数] [--columns=列数] [--slice=起点:个数] [--plugins=插件源码目录] [--list=插件标识] [--port=5811]';

const options = parseArguments(process.argv.slice(2));

/** 读一个整数参数：没写取 fallback，写了必须是不小于 minimum 的整数，否则打印用法后退出。 */
function integerOption(name, fallback, minimum = 1) {
  const text = options.get(name);
  if (text === undefined) return fallback;
  const value = Number(text);
  if (!Number.isInteger(value) || value < minimum) {
    console.error(`--${name} 必须是不小于 ${minimum} 的整数：${text}`);
    console.error(USAGE);
    process.exit(2);
  }
  return value;
}

const sourceDirectory = options.get('dir') ?? join(repositoryRoot, 'reference', 'study_roms', '其他学习机');
const frames = integerOption('frames', 600);
const only = options.get('only');
const outputDirectory = options.get('out') ?? join(repositoryRoot, 'build', 'ember', 'study-cards');
const pluginDirectory = options.get('plugins') ?? join(projectRoot, 'plugins');

const FRAME_WIDTH = 256;
const FRAME_HEIGHT = 240;
const SHEET_COLUMNS = integerOption('columns', 8);
const THUMB_SCALE = integerOption('thumb', 2);
const DEBUG_PORT = integerOption('port', 5811);
/** 连接令牌：每次运行随机生成，只有本脚本知道。 */
const DEBUG_TOKEN = randomBytes(16).toString('hex');
/** 连接调试服务：最多试这么多次，每次间隔这么多毫秒。 */
const CONNECT_ATTEMPTS = 40;
const CONNECT_INTERVAL_MS = 500;
const MIN_CONTENT_PIXELS = 200;

/** 参数 --slice=起点:个数 只取文件列表里的一段（缺省取全部）；写法不对时打印用法后退出。 */
function sliceRange() {
  const text = options.get('slice');
  if (!text) return [0];
  const [start, count] = text.split(':').map(Number);
  if (!Number.isInteger(start) || start < 0 || !Number.isInteger(count) || count < 1) {
    console.error(`--slice 必须写成“起点:个数”，起点不小于 0、个数不小于 1：${text}`);
    console.error(USAGE);
    process.exit(2);
  }
  return [start, start + count];
}

/** 递归列出目录下的 .nes 文件。 */
function listNesFiles(directory) {
  const files = [];
  for (const entry of readdirSync(directory, { withFileTypes: true })) {
    const full = join(directory, entry.name);
    if (entry.isDirectory()) files.push(...listNesFiles(full));
    else if (/\.nes$/i.test(entry.name)) files.push(full);
  }
  return files.sort((a, b) => a.localeCompare(b, 'zh-CN'));
}

/** 统计画面：不同颜色数与最常见颜色之外的像素数。 */
function analyze(rgba) {
  const counts = new Map();
  for (let i = 0; i < rgba.length; i += 4) {
    const key = (rgba[i] << 16) | (rgba[i + 1] << 8) | rgba[i + 2];
    counts.set(key, (counts.get(key) ?? 0) + 1);
  }
  let top = 0;
  for (const count of counts.values()) top = Math.max(top, count);
  const total = rgba.length / 4;
  return { colors: counts.size, content: total - top };
}

const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    table[n] = c >>> 0;
  }
  return table;
})();

function crc32(buffer) {
  let c = 0xffffffff;
  for (const byte of buffer) c = CRC_TABLE[(c ^ byte) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

/** 把 RGBA 像素编码成 PNG。 */
function encodePng(width, height, rgba) {
  const raw = Buffer.alloc((width * 4 + 1) * height);
  for (let y = 0; y < height; y++) {
    raw[y * (width * 4 + 1)] = 0;
    Buffer.from(rgba.buffer, rgba.byteOffset + y * width * 4, width * 4).copy(raw, y * (width * 4 + 1) + 1);
  }
  const chunk = (type, data) => {
    const body = Buffer.concat([Buffer.from(type, 'ascii'), data]);
    const length = Buffer.alloc(4);
    length.writeUInt32BE(data.length);
    const crc = Buffer.alloc(4);
    crc.writeUInt32BE(crc32(body));
    return Buffer.concat([length, body, crc]);
  };
  const header = Buffer.alloc(13);
  header.writeUInt32BE(width, 0);
  header.writeUInt32BE(height, 4);
  header[8] = 8;
  header[9] = 6;
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), chunk('IHDR', header), chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

/** 把若干画面按网格拼成一张图，每个画面按 THUMB_SCALE 的倍数缩小。 */
function buildSheet(images) {
  const cellWidth = Math.floor(FRAME_WIDTH / THUMB_SCALE);
  const cellHeight = Math.floor(FRAME_HEIGHT / THUMB_SCALE);
  const rows = Math.ceil(images.length / SHEET_COLUMNS);
  const width = cellWidth * SHEET_COLUMNS;
  const height = cellHeight * rows;
  const sheet = new Uint8Array(width * height * 4);
  images.forEach((rgba, index) => {
    if (!rgba) return;
    const originX = (index % SHEET_COLUMNS) * cellWidth;
    const originY = Math.floor(index / SHEET_COLUMNS) * cellHeight;
    for (let y = 0; y < cellHeight; y++) {
      for (let x = 0; x < cellWidth; x++) {
        const from = ((y * THUMB_SCALE) * FRAME_WIDTH + x * THUMB_SCALE) * 4;
        const to = ((originY + y) * width + originX + x) * 4;
        sheet[to] = rgba[from];
        sheet[to + 1] = rgba[from + 1];
        sheet[to + 2] = rgba[from + 2];
        sheet[to + 3] = 255;
      }
    }
  });
  return { width, height, png: encodePng(width, height, sheet) };
}

if (!existsSync(clientOut)) {
  console.error(`找不到调试客户端 ${clientOut}，先在 vscode 目录运行 npm run build`);
  process.exit(2);
}
const { EmberConnector } = require(join(clientOut, 'logic', 'debug-client', 'ember-connector.js'));
const { openWebSocket } = require(join(clientOut, 'infra', 'debug-client', 'web-socket-transport.js'));
const { FileEndpointResolver } = require(join(clientOut, 'infra', 'debug-client', 'endpoint-file.js'));

/** 打印核心写在用户数据目录里的 mapper 插件错误（插件清单无效时的原因在这里）。 */
function printPluginErrors(userData) {
  const visit = (directory) => {
    for (const name of readdirSync(directory)) {
      const path = join(directory, name);
      if (statSync(path).isDirectory()) visit(path);
      else if (name === 'errors.jsonl') {
        for (const line of readFileSync(path, 'utf8').split('\n')) if (line.includes('"mappers"')) console.log(line);
      }
    }
  };
  visit(userData);
}

mkdirSync(outputDirectory, { recursive: true });
const files = listNesFiles(sourceDirectory).filter((file) => !only || file.includes(only)).slice(...sliceRange());
console.log(`文件数 ${files.length}，每个运行 ${frames} 帧`);

const app = startApp({ args: [`--debug-port=${DEBUG_PORT}`, `--debug-token=${DEBUG_TOKEN}`] });
const results = [];
const images = [];
let client;
try {
  let lastError;
  for (let attempt = 0; attempt < CONNECT_ATTEMPTS && !client; attempt++) {
    await sleep(CONNECT_INTERVAL_MS);
    try {
      client = await new EmberConnector(openWebSocket, new FileEndpointResolver()).connectToEmber({ userDataDirectory: app.userData, clientName: 'study-cards' });
    } catch (error) {
      lastError = error;
    }
  }
  if (!client) throw new Error('连不上调试服务', { cause: lastError });
  await client.request('preferences.set', { id: 'mappers.developmentDirectory', value: pluginDirectory });
  if (options.has('list')) {
    await client.request('mappers.reload');
    console.log(JSON.stringify((await client.request('mappers.list')).plugins.filter((item) => options.get('list') === 'true' || item.id === options.get('list')), null, 1));
  }
  for (const file of files) {
    const name = relative(sourceDirectory, file);
    const result = { file: name };
    try {
      const loaded = await client.request('cartridges.load', { path: file, powerOn: true, resume: true });
      result.plugin = loaded.cartridge?.pluginId ?? null;
      result.host = loaded.cartridge?.host ?? null;
      await client.request('runtime.run', { frames, wait: true });
      const shot = await client.request('output.screenshot', { format: 'rgba' });
      const rgba = new Uint8Array(shot.data);
      const stats = analyze(rgba);
      result.colors = stats.colors;
      result.content = stats.content;
      result.pass = stats.colors >= 2 && stats.content >= MIN_CONTENT_PIXELS;
      images.push(rgba);
      if (options.has('full')) writeFileSync(join(outputDirectory, `${name.replace(/[\\/:*?"<>|\s]+/g, '_')}.png`), encodePng(FRAME_WIDTH, FRAME_HEIGHT, rgba));
      if (!result.pass) result.reason = `colors=${stats.colors} content=${stats.content}`;
      const status = await client.request('runtime.status');
      result.mode = status.mode;
    } catch (error) {
      result.pass = false;
      result.reason = error instanceof Error ? error.message : String(error);
      images.push(undefined);
    }
    results.push(result);
    console.log(`${result.pass ? '通过' : '失败'}  ${name}  ${result.plugin ?? ''}  ${result.reason ?? ''}`);
  }
} finally {
  client?.close();
  if (options.has('list')) printPluginErrors(app.userData);
  app.stop();
  removeUserData(app);
}

writeFileSync(join(outputDirectory, 'results.json'), JSON.stringify(results, null, 1));
if (!options.has('no-sheet')) {
  const sheet = buildSheet(images);
  writeFileSync(join(outputDirectory, 'sheet.png'), sheet.png);
  console.log(`汇总图 ${join(outputDirectory, 'sheet.png')}（${sheet.width}x${sheet.height}，按文件顺序从左到右、从上到下）`);
}
const passed = results.filter((item) => item.pass).length;
console.log(`通过 ${passed} / ${results.length}`);
process.exitCode = passed === results.length ? 0 : 1;
