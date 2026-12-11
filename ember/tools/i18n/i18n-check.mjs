/*
 * ------------------------------------------------------------------------
 * 名称：i18n-check.mjs
 * 说明：多语言检查：扫描程序里 tr、trf、trn、trNoop 调用的原文键，
 *       核对 ember/locales 里每种语言的语言包，并确认范围内的代码没有遗漏的汉字字面量。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：检查项：语言包里没有程序用到的多余键；占位符与原文一致；
 *       用 trn 的键是复数形式、其他键是文字，复数类别齐全；
 *       每种语言都译全了（--allow-missing 时缺译文只报告不算失败）；
 *       范围内（i18n-scope.json）没有遗漏的汉字字面量（--no-leftover 时跳过）。
 *       另有两个辅助命令：--missing 语言标签 打印该语言缺的键（JSON，
 *       值为空，供翻译），--keys 打印全部键与用法。
 * ------------------------------------------------------------------------
 */

import { readFileSync } from 'node:fs';
import { dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { analyzeFile, listSources } from './cpp-literals.mjs';
import { CATALOG_LANGUAGES } from './i18n-gen.mjs';

const EMBER_ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..');

/** 每种语言的复数形式至少要有的类别（程序里 pluralCategory 会选到的）。 */
const REQUIRED_PLURALS = {
  'zh-Hant': ['other'],
  en: ['one', 'other'],
  ja: ['other'],
  ko: ['other'],
  de: ['one', 'other'],
  fr: ['one', 'other'],
  ru: ['one', 'few', 'many']
};

/** 读取范围配置。 */
export function loadScope(root = EMBER_ROOT) {
  return JSON.parse(readFileSync(join(root, 'tools', 'i18n', 'i18n-scope.json'), 'utf8'));
}

/**
 * 扫描范围内全部源文件。
 * @param {string} root ember 目录。
 * @returns {{ keys: Map<string, { kinds: Set<string>, files: Set<string> }>,
 *   leftovers: { file: string, value: string, line: number }[] }} 键与遗漏的字面量。
 */
export function scanSources(root = EMBER_ROOT) {
  const scope = loadScope(root);
  const keys = new Map();
  const leftovers = [];
  for (const directory of scope.include) {
    for (const file of listSources(join(root, directory), scope.exclude)) {
      const relativePath = relative(root, file).replaceAll('\\', '/');
      const text = readFileSync(file, 'utf8');
      const { translated, untranslated } = analyzeFile(file);
      for (const call of translated) {
        if (!keys.has(call.key)) keys.set(call.key, { kinds: new Set(), files: new Set() });
        keys.get(call.key).kinds.add(call.function === 'trn' ? 'plural' : 'plain');
        keys.get(call.key).files.add(relativePath);
      }
      for (const item of untranslated) {
        leftovers.push({ file: relativePath, value: item.value, line: text.slice(0, item.start).split('\n').length });
      }
    }
  }
  return { keys, leftovers };
}

/** 取文字里的占位符名称集合。 */
function placeholders(text) {
  return new Set([...text.matchAll(/\{([^{}]+)\}/g)].map((match) => match[1]));
}

function sameSet(a, b) {
  return a.size === b.size && [...a].every((item) => b.has(item));
}

/** 读一种语言的源文件，文件不存在时返回空对象。 */
function readRawLocale(root, tag) {
  try {
    return JSON.parse(readFileSync(join(root, 'locales', `${tag}.json`), 'utf8'));
  } catch (error) {
    if (error.code === 'ENOENT') return {};
    throw error;
  }
}

/**
 * 核对全部语言包。
 * @param {string} root ember 目录。
 * @param {{ allowMissing?: boolean, leftover?: boolean }} options 选项。
 * @returns {{ problems: string[], coverage: Map<string, { translated:
 *   number, total: number }> }} 问题与每种语言的覆盖情况。
 */
export function check(root = EMBER_ROOT, options = {}) {
  const { keys, leftovers } = scanSources(root);
  const problems = [];
  for (const [key, usage] of keys) {
    if (usage.kinds.size > 1) problems.push(`“${key}”既用于 tr 又用于 trn：${[...usage.files].join('、')}`);
  }
  const coverage = new Map();
  for (const { tag } of CATALOG_LANGUAGES) {
    const data = readRawLocale(root, tag);
    let translated = 0;
    for (const [key, value] of Object.entries(data)) {
      const usage = keys.get(key);
      if (!usage) {
        problems.push(`${tag}：多余的键（程序里没有用到）：“${key}”`);
        continue;
      }
      const plural = usage.kinds.has('plural');
      if (plural) {
        if (value === null || typeof value !== 'object') {
          problems.push(`${tag}：“${key}”用于复数，译文要写成 {one, other…} 的形式`);
          continue;
        }
        const missing = REQUIRED_PLURALS[tag].filter((category) => typeof value[category] !== 'string' || value[category] === '');
        if (missing.length > 0) problems.push(`${tag}：“${key}”缺复数形式 ${missing.join('、')}`);
        for (const [category, text] of Object.entries(value)) {
          if (!sameSet(placeholders(text), placeholders(key))) problems.push(`${tag}：“${key}”的 ${category} 形式占位符与原文不一致`);
        }
      } else {
        if (typeof value !== 'string' || value === '') {
          problems.push(`${tag}：“${key}”的译文不是非空文字`);
          continue;
        }
        if (!sameSet(placeholders(value), placeholders(key))) problems.push(`${tag}：“${key}”的占位符与原文不一致：${value}`);
      }
      translated++;
    }
    coverage.set(tag, { translated, total: keys.size });
    if (!options.allowMissing && translated < keys.size) problems.push(`${tag}：还有 ${keys.size - translated} 条没有译文（共 ${keys.size} 条）`);
  }
  if (options.leftover !== false) {
    for (const item of leftovers) problems.push(`${item.file}:${item.line}：没有放进 tr 的汉字字面量“${item.value.length > 40 ? `${item.value.slice(0, 40)}…` : item.value}”`);
  }
  return { problems, coverage };
}

/** 命令行入口。 */
function main() {
  const args = process.argv.slice(2);
  if (args[0] === '--keys') {
    const { keys } = scanSources();
    console.log(JSON.stringify([...keys].map(([key, usage]) => ({ key, kind: [...usage.kinds][0], files: [...usage.files] })), null, 1));
    return;
  }
  if (args[0] === '--missing') {
    const tag = args[1];
    const { keys } = scanSources();
    const data = readRawLocale(EMBER_ROOT, tag);
    const result = {};
    for (const [key, usage] of keys) {
      if (data[key] !== undefined) continue;
      result[key] = usage.kinds.has('plural') ? Object.fromEntries(REQUIRED_PLURALS[tag].map((category) => [category, ''])) : '';
    }
    console.log(JSON.stringify(result, null, 1));
    return;
  }
  const { problems, coverage } = check(EMBER_ROOT, { allowMissing: args.includes('--allow-missing'), leftover: !args.includes('--no-leftover') });
  for (const [tag, { translated, total }] of coverage) console.log(`${tag}：${translated}/${total}`);
  if (problems.length > 0) {
    const shown = problems.slice(0, 60);
    console.error(`\n多语言检查发现 ${problems.length} 个问题：\n${shown.join('\n')}${problems.length > shown.length ? `\n……还有 ${problems.length - shown.length} 个` : ''}`);
    process.exit(1);
  }
  console.log('多语言检查通过。');
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) main();
