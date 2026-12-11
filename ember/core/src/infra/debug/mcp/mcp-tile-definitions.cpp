/*
 * ------------------------------------------------------------------------
 * 名称：mcp-tile-definitions.cpp
 * 说明：MCP 图块工具的名称、说明与参数描述（emu_tiles）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：说明是写给 AI 看的，写清用途、动作、参数与返回；
 *       参数描述的 JSON Schema 与 mcp-tile-tools.cpp
 *       读取的参数一致。
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-emulator-definitions.hpp"

namespace ember::infra::debug {

const McpToolDefinition TOOL_TILES{
    "emu_tiles",
    R"DESC(图块与字模：看懂、导出、替换内存里的图形数据；给 NES 游戏改 CHR 字体与图形、给学习机改字库字模用（emu_ppu 只画 PPU 当前看到的内容，这个工具直接读整块 ROM 或内存）。图块是 8×8 像素的小图，按格式排列：2bpp（默认，NES 的 2 位平面，每图块 16 字节）、1bpp（每像素 1 位，字库字模，每行 tileWidth/8 字节，宽高可以是 8 或 16，16×16 的汉字字模是 32 字节）、gb2bpp（GB 的 2 位交错）。action 为：banks（默认，列出能看图块的内存空间及按 bankSize（默认 4096）分的 bank 个数；NES 的图形在 cart.chr，CHR RAM 的游戏看 ppu 空间）、export（把 space（默认 cart.chr）里的图块画成 PNG：用 bank（和 banks 个数，默认 1）指定第几个 bank，或用 address、length 指定范围；不指定范围时画整个空间；columns 是每行几个图块（默认 16），scale 是放大倍数，palette 是 4 个 RRGGBB 颜色，file 可以把 PNG 存到调试输出目录，图片同时直接返回）、import（把调试输出目录里的 PNG file 转回图块字节写进 space 的 address 或 bank 处：图片宽高必须是图块尺寸的整数倍，像素取最接近 palette 的颜色，所以格式、palette、scale 要与导出时一致；写进卡带 ROM 空间时改的是内存里的 ROM 副本，要留下来用 emu_rom 的 save 或 makePatch）。典型流程：export 看图 → 在电脑上改 PNG（保持四种颜色，不要缩放图片）→ 把改好的 PNG 放进调试输出目录 → import 写回 → emu_screen 看效果。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "banks",
        "export",
        "import"
      ],
      "description": "操作，默认 banks"
    },
    "space": {
      "type": "string",
      "minLength": 1,
      "maxLength": 64,
      "description": "内存空间，默认 cart.chr"
    },
    "bank": {
      "type": "integer",
      "minimum": 0,
      "maximum": 1048576,
      "description": "第几个 bank（从 0 起，每个 bankSize 字节）；给了就不用 address、length"
    },
    "banks": {
      "type": "integer",
      "minimum": 1,
      "maximum": 4096,
      "description": "export 从 bank 起连续画几个 bank，默认 1"
    },
    "bankSize": {
      "type": "integer",
      "minimum": 256,
      "maximum": 1048576,
      "description": "bank 的字节数，默认 4096"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "起始地址（十六进制字符串或整数），默认 0"
    },
    "length": {
      "type": "integer",
      "minimum": 1,
      "maximum": 16777216,
      "description": "export 的字节数，默认到空间末尾"
    },
    "format": {
      "type": "string",
      "enum": [
        "1bpp",
        "2bpp",
        "gb2bpp"
      ],
      "description": "图块排列，默认 2bpp"
    },
    "tileWidth": {
      "type": "integer",
      "minimum": 8,
      "maximum": 16,
      "description": "1bpp 的图块宽度，8 或 16，默认 8"
    },
    "tileHeight": {
      "type": "integer",
      "minimum": 8,
      "maximum": 16,
      "description": "1bpp 的图块高度，8 或 16，默认 8"
    },
    "lsbFirst": {
      "type": "boolean",
      "description": "1bpp 最低位在最左边，默认 false（最高位在最左边）"
    },
    "columns": {
      "type": "integer",
      "minimum": 1,
      "maximum": 256,
      "description": "export 每行几个图块，默认 16"
    },
    "scale": {
      "type": "integer",
      "minimum": 1,
      "maximum": 16,
      "description": "整数放大倍数，默认 1；import 的图片放大了几倍就填几"
    },
    "palette": {
      "type": "array",
      "items": {
        "type": "string",
        "minLength": 6,
        "maxLength": 7
      },
      "minItems": 4,
      "maxItems": 4,
      "description": "四种颜色 RRGGBB，默认四级灰度（000000、555555、AAAAAA、FFFFFF）；1bpp 用第 1 与第 4 种"
    },
    "file": {
      "type": "string",
      "minLength": 1,
      "maxLength": 100,
      "description": "调试输出目录下的文件名，只能含字母、数字、点、下划线、短横线与空格；export 可选（存 PNG），import 必填（要导入的 PNG）"
    },
    "inline": {
      "type": "boolean",
      "description": "export 是否把图片直接返回，默认 true；只想存文件时设为 false"
    }
  },
  "additionalProperties": false
})JSON"};

}  // namespace ember::infra::debug
