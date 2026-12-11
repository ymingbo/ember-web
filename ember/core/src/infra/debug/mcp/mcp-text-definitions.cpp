/*
 * ------------------------------------------------------------------------
 * 名称：mcp-text-definitions.cpp
 * 说明：MCP 游戏文本工具的名称、说明与参数描述（emu_text）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：说明是写给 AI 看的，写清用途、动作、参数与返回；
 *       参数描述的 JSON Schema 与 mcp-text-tools.cpp
 *       读取的参数一致。
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-emulator-definitions.hpp"

namespace ember::infra::debug {

const McpToolDefinition TOOL_TEXT{
    "emu_text",
    R"DESC(游戏文本：找出 ROM 或内存里的文字，按码表解码成能读的字，把译文编码回字节，找指向文字的指针，取出整张指针表里的全部字符串；汉化、改对话用。只读内存，不修改任何东西（改 ROM 用 emu_rom，改磁盘用 emu_disk）。码表 table 是 .tbl 格式的文字，每行 “十六进制字节=文字”，如 “41=A” 与 “8140=　”（一个码可以是 1 到 4 字节），“/00” 声明结束字节，“\n” 表示换行；没有给 table 时按 ASCII 处理。space 默认 cart.prg（NES 程序 ROM），整机用 cpu 或其他空间；address 是在这个空间里的偏移，不是 CPU 地址。action 为：relative（相对搜索：不知道码表时，给一个游戏里出现过的词 text（3 到 64 个字符），按相邻字母的字节差找出可能存放它的位置；返回每处的偏移 offset、字节 bytes、shift（字节值减 ASCII 码）和能直接用的 table 码表行；可用 address、length 限定范围，limit 限制个数）、decode（把 address 起 length 字节（默认 256）按 table 解码成文字，没有码表的字节写成 [XX]，结束字节写成 <END> 并换行）、encode（把 text 按 table 编码成十六进制字节 hex，terminator 是要追加的结束字节如 “00”；码表里没有的字符会报错，要写原始字节在 text 里写 [XX]）、pointers（找指向某个位置的指针：value 是要找的指针值如 $9A3C，或者给 target（文字在空间里的偏移）加 base（指针值减偏移，默认 0）；size 是指针字节数 2 或 3，bigEndian 为 true 表示高字节在前；返回每处命中位置和接着的几项指针，一眼看出是不是指针表）、extract（按指针表取出全部字符串：address 是指针表的偏移，count 是指针个数（最多 2048），size、bigEndian 同上，base 是指针值减文字偏移，textSpace 是文字所在的空间（默认同 space），maxLength 是单个字符串最多多少字节（默认 128），terminator 或码表里的 /XX 是结束字节；返回每个指针的值、指向的偏移和解码出的文字）。返回的 text 是可以直接阅读的结果。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "relative",
        "decode",
        "encode",
        "pointers",
        "extract"
      ],
      "description": "操作"
    },
    "space": {
      "type": "string",
      "minLength": 1,
      "maxLength": 64,
      "description": "内存空间，默认 cart.prg"
    },
    "text": {
      "type": "string",
      "minLength": 1,
      "description": "relative 要找的词（游戏里出现过的原文，3 到 64 个字符）；encode 要编码的文字"
    },
    "table": {
      "type": "string",
      "description": ".tbl 格式的码表文字，每行 “十六进制字节=文字”，“/XX” 声明结束字节；省略按 ASCII"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "在空间里的起始偏移（十六进制字符串或整数），默认 0；pointers 里是搜索范围的起点，extract 里是指针表的位置"
    },
    "length": {
      "type": "integer",
      "minimum": 1,
      "maximum": 16777216,
      "description": "字节数；relative、pointers 默认到空间末尾，decode 默认 256（最多 65536）"
    },
    "limit": {
      "type": "integer",
      "minimum": 1,
      "maximum": 200,
      "description": "relative 最多返回几处，默认 30"
    },
    "terminator": {
      "type": "string",
      "description": "结束字节，十六进制，多个用空格分开，如 “00” 或 “FF 00”；encode 里是追加在末尾的字节，decode、extract 里是字符串的结尾"
    },
    "value": {
      "type": [
        "string",
        "integer"
      ],
      "description": "pointers 要找的指针值，如 $9A3C；与 target 二选一"
    },
    "target": {
      "type": [
        "string",
        "integer"
      ],
      "description": "pointers 里文字在空间里的偏移；与 base 相加得到指针值"
    },
    "base": {
      "type": [
        "string",
        "integer"
      ],
      "description": "指针值减文字偏移，默认 0；NES 的 PRG 常是 $8000（固定在 $8000 处的 32 KiB 程序）或 bank 起始地址减 bank 在文件里的偏移"
    },
    "size": {
      "type": "integer",
      "minimum": 2,
      "maximum": 3,
      "description": "指针的字节数，默认 2"
    },
    "bigEndian": {
      "type": "boolean",
      "description": "指针高字节在前，默认 false（6502 是低字节在前）"
    },
    "count": {
      "type": "integer",
      "minimum": 1,
      "maximum": 2048,
      "description": "extract 的指针个数"
    },
    "textSpace": {
      "type": "string",
      "minLength": 1,
      "maxLength": 64,
      "description": "extract 里文字所在的空间，默认同 space"
    },
    "maxLength": {
      "type": "integer",
      "minimum": 1,
      "maximum": 4096,
      "description": "extract 里单个字符串最多读多少字节，默认 128"
    }
  },
  "required": [
    "action"
  ],
  "additionalProperties": false
})JSON"};

}  // namespace ember::infra::debug
