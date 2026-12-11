/*
 * ------------------------------------------------------------------------
 * 名称：cpp-literals.mjs
 * 说明：多语言工具共用：从 C++ 源文件里找出字符串字面量（跳过注释与字符常量），
 *       识别 tr、trf、trn、trNoop 调用里的原文键，以及不在这些调用里的含汉字字面量。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：不是完整的 C++ 解析器：只做词法层面的扫描，
 *       足以覆盖本项目的写法；相邻的字面量（"甲" "乙"）合并成一个；
 *       #include 行里的路径不算字面量。
 * ------------------------------------------------------------------------
 */

import { readdirSync, readFileSync, statSync } from 'node:fs';
import { join } from 'node:path';

/** 取译文的函数名：调用的第一个参数是原文键。 */
export const TRANSLATE_FUNCTIONS = new Set(['tr', 'trf', 'trn', 'trNoop']);

const HAN = /[\u3400-\u9fff]/;

/** 反转义 C++ 普通字符串里的内容。 */
function unescape(raw) {
  return raw.replace(/\\(x[0-9a-fA-F]+|[0-7]{1,3}|.)/g, (_, code) => {
    switch (code[0]) {
      case 'n': return '\n';
      case 't': return '\t';
      case 'r': return '\r';
      case '"': return '"';
      case "'": return "'";
      case '\\': return '\\';
      case '?': return '?';
      case 'x': return String.fromCharCode(parseInt(code.slice(1), 16));
      default:
        return /^[0-7]/.test(code) ? String.fromCharCode(parseInt(code, 8)) : code;
    }
  });
}

/**
 * 扫描一个源文件，返回词法单元：字符串字面量（已合并相邻的）、标识符与标点。
 * @param {string} text 源文件内容。
 * @returns {{ kind: 'string' | 'id' | 'punct', value: string, start: number,
 *   end: number, pieces?: { start: number, end: number }[] }[]} 单元。
 */
export function tokenize(text) {
  const tokens = [];
  const n = text.length;
  let i = 0;
  let lineStart = true;
  while (i < n) {
    const c = text[i];
    const d = text[i + 1];
    if (c === '\n') {
      lineStart = true;
      i++;
      continue;
    }
    if (c === ' ' || c === '\t' || c === '\r') {
      i++;
      continue;
    }
    if (lineStart && c === '#') {
      // 预处理行：到行尾（含续行）；#include 里的路径不是字面量，其他预处理行也不扫描
      while (i < n && text[i] !== '\n') {
        if (text[i] === '\\' && text[i + 1] === '\n') i++;
        i++;
      }
      continue;
    }
    lineStart = false;
    if (c === '/' && d === '/') {
      while (i < n && text[i] !== '\n') i++;
      continue;
    }
    if (c === '/' && d === '*') {
      const close = text.indexOf('*/', i + 2);
      i = close < 0 ? n : close + 2;
      continue;
    }
    // 原始字符串 R"分隔符(…)分隔符"，前面可有 u8、u、U、L 前缀
    const rawMatch = /^(?:u8|u|U|L)?R"([^()\\ ]{0,16})\(/.exec(text.slice(i, i + 24));
    if (rawMatch && (i === 0 || !/[A-Za-z0-9_]/.test(text[i - 1]))) {
      const delimiter = rawMatch[1];
      const bodyStart = i + rawMatch[0].length;
      const close = text.indexOf(`)${delimiter}"`, bodyStart);
      if (close < 0) break;
      const end = close + delimiter.length + 2;
      tokens.push({ kind: 'string', value: text.slice(bodyStart, close), start: i, end, pieces: [{ start: i, end }] });
      i = end;
      continue;
    }
    const prefix = /^(?:u8|u|U|L)"/.exec(text.slice(i, i + 3));
    if (c === '"' || (prefix && (i === 0 || !/[A-Za-z0-9_]/.test(text[i - 1])))) {
      const start = i;
      i += c === '"' ? 1 : prefix[0].length;
      const bodyStart = i;
      while (i < n && text[i] !== '"') {
        if (text[i] === '\\') i++;
        i++;
      }
      tokens.push({ kind: 'string', value: unescape(text.slice(bodyStart, i)), start, end: i + 1, pieces: [{ start, end: i + 1 }] });
      i++;
      continue;
    }
    if (c === "'") {
      i++;
      while (i < n && text[i] !== "'") {
        if (text[i] === '\\') i++;
        i++;
      }
      i++;
      continue;
    }
    if (/[A-Za-z_]/.test(c)) {
      const start = i;
      while (i < n && /[A-Za-z0-9_]/.test(text[i])) i++;
      tokens.push({ kind: 'id', value: text.slice(start, i), start, end: i });
      continue;
    }
    if (/[0-9]/.test(c)) {
      while (i < n && /[0-9A-Za-z_.']/.test(text[i])) i++;
      continue;
    }
    tokens.push({ kind: 'punct', value: c, start: i, end: i + 1 });
    i++;
  }
  // 合并相邻的字符串字面量
  const merged = [];
  for (const token of tokens) {
    const previous = merged[merged.length - 1];
    if (token.kind === 'string' && previous?.kind === 'string') {
      previous.value += token.value;
      previous.end = token.end;
      previous.pieces.push(...token.pieces);
    } else {
      merged.push(token);
    }
  }
  return merged;
}

/**
 * 分析一个源文件：translated 是 tr 系列调用里的原文键，
 * untranslated 是不在这些调用里的含汉字字面量。
 * @param {string} text 源文件内容。
 * @returns {{ translated: { function: string, key: string, start: number }[],
 *   untranslated: { value: string, start: number, end: number }[] }} 结果。
 */
export function analyze(text) {
  const tokens = tokenize(text);
  const translated = [];
  const untranslated = [];
  for (let i = 0; i < tokens.length; i++) {
    const token = tokens[i];
    if (token.kind !== 'string') continue;
    const open = tokens[i - 1];
    const name = tokens[i - 2];
    if (open?.value === '(' && name?.kind === 'id' && TRANSLATE_FUNCTIONS.has(name.value)) {
      translated.push({ function: name.value, key: token.value, start: token.start });
    } else if (HAN.test(token.value)) {
      // 同一行带 i18n-ignore 的字面量不要求翻译（编译期提示、给开发者的断言消息等）
      const lineStart = text.lastIndexOf('\n', token.start) + 1;
      const lineEnd = text.indexOf('\n', token.start);
      if (text.slice(lineStart, lineEnd < 0 ? text.length : lineEnd).includes('i18n-ignore')) continue;
      untranslated.push({ value: token.value, start: token.start, end: token.end });
    }
  }
  return { translated, untranslated };
}

/** 递归列出目录下的 C++ 源文件（.cpp、.hpp、.h），跳过路径里含 skip 中任一片段的。 */
export function listSources(directory, skip = []) {
  const result = [];
  const walk = (current) => {
    for (const name of readdirSync(current)) {
      const full = join(current, name);
      const normalized = full.replaceAll('\\', '/');
      if (skip.some((part) => normalized.includes(part))) continue;
      if (statSync(full).isDirectory()) walk(full);
      else if (/\.(cpp|hpp|h)$/.test(name)) result.push(full);
    }
  };
  walk(directory);
  return result;
}

/** 读取并分析文件。 */
export function analyzeFile(file) {
  return analyze(readFileSync(file, 'utf8'));
}
