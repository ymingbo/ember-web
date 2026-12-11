/*
 * ------------------------------------------------------------------------
 * 名称：mcp-disasm-definitions.cpp
 * 说明：MCP 代码研究与比较工具的名称、说明与参数描述（emu_disasm、emu_banks、emu_compare）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：说明是写给 AI 看的，写清用途、动作、参数与返回；
 *       参数描述的 JSON Schema 与 mcp-disasm-tools.cpp、
 *       mcp-compare-tools.cpp 读取的参数一致。
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-emulator-definitions.hpp"

namespace ember::infra::debug {

const McpToolDefinition TOOL_DISASM{
    "emu_disasm",
    R"DESC(整块反汇编与找引用（NES 卡带）：把整个 PRG 按“代码与数据标记”反汇编成带标号的汇编源文件，或静态找出哪些指令引用了某个地址。action 为：source（默认，生成源文件：file 是输出的文件名，存到调试输出目录；标记来自 cdl 文件（emu_record 的 cdl 保存到调试输出目录的文件），省略 cdl 时用内存里现有的标记（先用 emu_record 开始 cdl、让游戏跑到各个画面再用）；标了代码的字节写成指令，其余写成 .byte，跳转、调用、分支的目标写成 sub_bank_地址 或 loc_bank_地址 的标号，每个 bank 一段 .segment；org 是 bank 的起始 CPU 地址（默认 $8000），bankSize 是 bank 大小（省略时不大于 32 KiB 的 PRG 不分 bank，更大的按 16 KiB），lastBankOrg 是最后一个固定 bank 的起始地址（省略时 16 KiB 的 bank 放 $C000）；标记越全，反汇编越完整，没跑到的代码会留在 .byte 里；返回 file 路径、banks、codeBytes、dataBytes、labels、lines）、xref（静态找引用：target 是要查的 CPU 地址如 $C123，扫描 space（默认 cart.prg）里所有 JSR、JMP、LDA、STA 等带 16 位地址的指令，返回命中的偏移、指令与种类 call、jump、read、write、modify；kind 过滤种类，address、length 限定范围，limit 限制个数；会有碰巧相同的数据造成的误报）。只读，不改变机器。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "source",
        "xref"
      ],
      "description": "操作，默认 source"
    },
    "file": {
      "type": "string",
      "minLength": 1,
      "maxLength": 100,
      "description": "source 输出的汇编源文件名（存到调试输出目录），建议以 .s 结尾"
    },
    "cdl": {
      "type": "string",
      "minLength": 1,
      "maxLength": 100,
      "description": "source 用的 CDL 标记文件名（调试输出目录里）；省略用内存里现有的标记"
    },
    "org": {
      "type": [
        "string",
        "integer"
      ],
      "description": "source 每个 bank 的起始 CPU 地址，默认 $8000"
    },
    "bankSize": {
      "type": "integer",
      "minimum": 256,
      "maximum": 65536,
      "description": "source 的 bank 字节数"
    },
    "lastBankOrg": {
      "type": [
        "string",
        "integer"
      ],
      "description": "source 最后一个（固定）bank 的起始 CPU 地址"
    },
    "target": {
      "type": [
        "string",
        "integer"
      ],
      "description": "xref 要查谁引用它的 CPU 地址"
    },
    "space": {
      "type": "string",
      "minLength": 1,
      "maxLength": 64,
      "description": "xref 扫描的空间，默认 cart.prg"
    },
    "kind": {
      "type": "string",
      "enum": [
        "any",
        "call",
        "jump",
        "read",
        "write",
        "modify"
      ],
      "description": "xref 只要这种引用，默认 any"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "xref 扫描范围的起始偏移，默认 0"
    },
    "length": {
      "type": "integer",
      "minimum": 1,
      "maximum": 16777216,
      "description": "xref 扫描的字节数，默认到空间末尾"
    },
    "limit": {
      "type": "integer",
      "minimum": 1,
      "maximum": 1000,
      "description": "xref 最多返回几处，默认 100"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_BANKS{
    "emu_banks",
    R"DESC(bank 切换记录：让机器边运行边记录 CPU 地址空间里的卡带 bank 映射什么时候变了、变成了什么（NES 卡带分 bank 时，用来弄清“这段代码在 ROM 的哪里”“游戏什么时候换了 bank”）。每运行 step 帧（默认 1）采样一次 CPU 地址 address 到 endAddress（默认 $8000 到 $FFFF）的映射，映射变了就记下帧号和新的段（每段是 CPU 地址范围加存储区加存储区里的偏移）。一共运行 frames 帧（默认 600，最多 100000），最多记 200 次变化；运行期间机器会照常运行，所以先让游戏进入要研究的场景，再调用。granularity 是采样粒度（2 的幂，默认 1024，bank 小于 1 KiB 的卡带用 256）。要知道是哪条指令写了 mapper 寄存器，另外用 emu_access 对 $8000 到 $FFFF 记写。机器要通电。返回 frames（实际运行的帧数）、changes（变化次数）、stopped、text（逐次的记录）。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "frames": {
      "type": "integer",
      "minimum": 1,
      "maximum": 100000,
      "description": "一共运行多少帧，默认 600"
    },
    "step": {
      "type": "integer",
      "minimum": 1,
      "maximum": 600,
      "description": "每隔多少帧采样一次，默认 1"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "要看的起始 CPU 地址，默认 $8000"
    },
    "endAddress": {
      "type": [
        "string",
        "integer"
      ],
      "description": "要看的结束 CPU 地址（含），默认 $FFFF"
    },
    "granularity": {
      "type": "integer",
      "minimum": 1,
      "maximum": 4096,
      "description": "采样粒度，2 的幂，默认 1024"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_COMPARE{
    "emu_compare",
    R"DESC(比较：把现在的画面或机器状态与之前记下的比较，看改动（改了 ROM、金手指、输入）前后有什么区别。action 为：shot（把现在的画面按 name 记下，最多保存 8 个）、screen（拿现在的画面与记下的 name 比较，返回不同的像素数、百分比、不同区域的外框、按 8×8 格子统计的差异图，用来确认改动影响了画面的哪里；threshold 是每个颜色通道允许的差，默认 0）、state（把现在的 CPU、PPU、mapper 状态按 name 记下）、stateDiff（拿现在的状态与记下的 name 比较，other 给了就拿记下的 name 与 other 两个比较，列出变了的状态项与新旧值）、list（列出记下的画面与状态）、clear（清除全部）。机器要通电。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "shot",
        "screen",
        "state",
        "stateDiff",
        "list",
        "clear"
      ],
      "description": "操作"
    },
    "name": {
      "type": "string",
      "minLength": 1,
      "maxLength": 32,
      "description": "记下的画面或状态的名字；shot、screen、state、stateDiff 要给"
    },
    "other": {
      "type": "string",
      "minLength": 1,
      "maxLength": 32,
      "description": "stateDiff 与 name 比较的另一份记下的状态；省略时与现在的状态比较"
    },
    "threshold": {
      "type": "integer",
      "minimum": 0,
      "maximum": 255,
      "description": "screen 每个颜色通道允许的差，默认 0"
    }
  },
  "required": [
    "action"
  ],
  "additionalProperties": false
})JSON"};

}  // namespace ember::infra::debug
