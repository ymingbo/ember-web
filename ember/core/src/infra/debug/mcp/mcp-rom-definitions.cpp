/*
 * ------------------------------------------------------------------------
 * 名称：mcp-rom-definitions.cpp
 * 说明：MCP ROM 改写工具的名称、说明与参数描述（emu_rom）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：说明是写给 AI 看的，写清用途、动作、参数与返回；参数描述的 JSON Schema 与 mcp-rom-tools.cpp
 *       读取的参数一致。
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-emulator-definitions.hpp"

namespace ember::infra::debug {

const McpToolDefinition TOOL_ROM{
    "emu_rom",
    R"DESC(改写卡带 ROM：给 NES 游戏做汉化、改数值、打补丁用（emu_memory 不能写 ROM，只有这个工具能）。改动只发生在内存里的 ROM 副本，立即生效（机器马上读到新内容），原 .nes 文件不会被改；换卡带后改动消失，要留下来就用 save 存成新的 .nes 或用 makePatch 生成补丁。要先载入卡带并通电。ROM 的空间名是 cart.<存储区标识>，常见的是 cart.prg（程序）与 cart.chr（图形），可以用 emu_memory 的 spaces 或 action=status 看到。address 是在这块存储区里的偏移（不是 CPU 地址；用 emu_map 或 emu_inspect 的地址解析得到偏移）。action 为：status（默认，每块 ROM 的大小和被改了多少字节 changed）、write（写入：hex 是十六进制字节如 "A9 01 8D 00 02"，或 file 是调试输出目录里的文件，写入它的全部内容；space 默认 cart.prg，address 默认 0）、revert（还原：给 space 只还原这一块，省略则全部还原）、save（把当前卡带存成调试输出目录下名为 file 的 .nes 文件，文件头按卡带信息重新生成，iNES 格式，不含训练器与 NES 2.0 的 RAM 大小项）、makePatch（生成补丁文件 file：刚载入时的卡带与现在的差别；format 为 ips（默认，最大 16 MiB）或 bps；补丁里的偏移按存出的 .nes 文件算，含 16 字节文件头）、applyPatch（把调试输出目录里的 IPS 或 BPS 补丁 file 应用到当前卡带；补丁不能改变文件大小；BPS 会核对原内容是否一致）。返回 storages（每块 ROM 的 space、section、size、changed）、changed（总改动字节数），write 与 applyPatch 还有 written，save 与 makePatch 还有 file 与 fileSize。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "status",
        "write",
        "revert",
        "save",
        "makePatch",
        "applyPatch"
      ],
      "description": "操作，默认 status"
    },
    "space": {
      "type": "string",
      "minLength": 1,
      "maxLength": 64,
      "description": "ROM 空间，如 cart.prg、cart.chr；write 默认 cart.prg，revert 省略为全部"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "write 的起始偏移（在这块存储区里，十六进制字符串或整数），默认 0"
    },
    "hex": {
      "type": "string",
      "minLength": 1,
      "description": "write 要写入的十六进制字节，如 \"A9 01 8D 00 02\"；与 file 二选一"
    },
    "file": {
      "type": "string",
      "minLength": 1,
      "maxLength": 100,
      "description": "调试输出目录下的文件名，只能含字母、数字、点、下划线、短横线与空格；write 是要写入的文件（与 hex 二选一），save、makePatch、applyPatch 要给"
    },
    "format": {
      "type": "string",
      "enum": [
        "ips",
        "bps"
      ],
      "description": "makePatch 的补丁格式，默认 ips"
    }
  },
  "additionalProperties": false
})JSON"};

}  // namespace ember::infra::debug
