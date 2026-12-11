/*
 * ------------------------------------------------------------------------
 * 名称：i18n-gen.mjs
 * 说明：把语言包源文件（ember/locales/*.json）
 *       生成成 C++ 的静态语言包（core/src/shared/i18n/generated/catalog-*.cpp），编进程序。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：键是简体中文原文；值是译文，复数形式写成 { "one":
 *       "…", "other": "…" }，生成时键变成“原文\037类别”；
 *       条目按键的 UTF-8 字节顺序排序，程序里用二分查找；没有对应源文件的语言生成空语言包。
 *       生成的文件不提交，构建与测试前由 test-core.mjs、
 *       win32-cmake.mjs 调用；命令行直接运行：node tools/i18n/i18n-gen.mjs。
 * ------------------------------------------------------------------------
 */

import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

/** ember 目录。 */
const EMBER_ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..', '..');

/** 需要语言包的语言：标签与 C++ 里的名字（简体中文是原文，不需要语言包）。 */
export const CATALOG_LANGUAGES = [
  { tag: 'zh-Hant', name: 'ZhHant' },
  { tag: 'en', name: 'En' },
  { tag: 'ja', name: 'Ja' },
  { tag: 'ko', name: 'Ko' },
  { tag: 'de', name: 'De' },
  { tag: 'fr', name: 'Fr' },
  { tag: 'ru', name: 'Ru' }
];

/** 复数形式的键里，原文与类别之间的分隔符。 */
export const PLURAL_SEPARATOR = '\u001f';

/**
 * 读取一种语言的源文件，展开复数形式，返回键值对。
 * @param {string} root ember 目录。
 * @param {string} tag 语言标签。
 * @returns {Map<string, string>} 键到译文；文件不存在时为空。
 */
export function readLocale(root, tag) {
  const file = join(root, 'locales', `${tag}.json`);
  const entries = new Map();
  if (!existsSync(file)) return entries;
  const data = JSON.parse(readFileSync(file, 'utf8'));
  for (const [key, value] of Object.entries(data)) {
    if (typeof value === 'string') {
      entries.set(key, value);
    } else if (value !== null && typeof value === 'object') {
      for (const [category, text] of Object.entries(value)) {
        if (typeof text !== 'string') throw new Error(`${file}：“${key}”的复数形式 ${category} 不是文字`);
        entries.set(`${key}${PLURAL_SEPARATOR}${category}`, text);
      }
    } else {
      throw new Error(`${file}：“${key}”的值既不是文字也不是复数形式`);
    }
  }
  return entries;
}

/** 把文字写成 C++ 字符串字面量（UTF-8 原样，转义反斜杠、引号、换行与控制字符）。 */
function literal(text) {
  let out = '';
  for (const c of text) {
    const code = c.codePointAt(0);
    if (c === '\\') out += '\\\\';
    else if (c === '"') out += '\\"';
    else if (c === '\n') out += '\\n';
    else if (c === '\r') out += '\\r';
    else if (c === '\t') out += '\\t';
    else if (code < 0x20) out += `\\${code.toString(8).padStart(3, '0')}`;
    else out += c;
  }
  return `"${out}"`;
}

/** 生成一种语言的 C++ 源文件内容。 */
function catalogSource(language, entries) {
  const sorted = [...entries].toSorted((a, b) => Buffer.compare(Buffer.from(a[0], 'utf8'), Buffer.from(b[0], 'utf8')));
  const rows = sorted.map(([key, value]) => `    {${literal(key)}, ${literal(value)}},`);
  const body = rows.length > 0 ? `\nconst CatalogEntry kEntries[] = {\n${rows.join('\n')}\n};\n` : '\nconst CatalogEntry kEntries[] = {{"", ""}};\n';
  return `// 由 tools/i18n/i18n-gen.mjs 根据 locales/${language.tag}.json 生成，不要手改。

#include "shared/i18n/i18n.hpp"

namespace ember::i18n::generated {

namespace {
${body}}  // namespace

extern const Catalog kCatalog${language.name};
const Catalog kCatalog${language.name} = {kEntries, ${sorted.length}};

}  // namespace ember::i18n::generated
`;
}

/**
 * 生成全部语言包的 C++ 文件。
 * @param {string} root ember 目录。
 * @returns {number} 写出的条目总数。
 */
export function generateCatalogs(root = EMBER_ROOT) {
  const directory = join(root, 'core', 'src', 'shared', 'i18n', 'generated');
  mkdirSync(directory, { recursive: true });
  let total = 0;
  for (const language of CATALOG_LANGUAGES) {
    const entries = readLocale(root, language.tag);
    total += entries.size;
    const text = catalogSource(language, entries);
    const file = join(directory, `catalog-${language.tag}.cpp`);
    // 内容不变时不重写，免得每次构建都触发重新编译
    if (!existsSync(file) || readFileSync(file, 'utf8') !== text) writeFileSync(file, text, 'utf8');
  }
  return total;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  console.log(`语言包已生成，共 ${generateCatalogs()} 条译文。`);
}
