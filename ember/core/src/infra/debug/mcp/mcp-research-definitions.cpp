/*
 * ------------------------------------------------------------------------
 * 名称：mcp-research-definitions.cpp
 * 说明：MCP 研究类模拟器工具的定义：emu_search、
 *       emu_cheat、emu_memory、emu_access、emu_eval、emu_watch。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：声明在 mcp-emulator-definitions.hpp，
 *       实现在 mcp-search-tools.cpp 与 mcp-analysis-tools.cpp。
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-emulator-definitions.hpp"

namespace ember::infra::debug {

const McpToolDefinition TOOL_SEARCH{
    "emu_search",
    R"DESC(内存搜索（找生命值、金钱、分数等变量在哪个地址）。action：start 开始（要 space，可给 address、length、width 1、2、4、signed、bigEndian，也可以用 compare 与 value 立刻筛一遍；返回搜索编号 id）、filter 筛选（要 id 与 compare：重新读一份内存，筛掉不符合的地址）、list 列出还符合条件的地址与值（可给 offset、limit）、close 结束并释放快照。compare：any 不筛，只把现在的内存当作“上一次”；equal、notEqual、greater、greaterEqual、less、lessEqual 与 value 比较（value 必填）；changed、unchanged 与上一次相比变了、没变；increased、decreased 与上一次相比变大、变小（给了 value 时必须正好变这么多）。典型用法：start 一次（compare 用 any 或 equal），让游戏里的数值变化（emu_run、emu_input），再 filter，重复到只剩几个地址，用 list 查看，最后用 emu_cheat 冻结。快照与候选保存在 Ember 里，不占对话篇幅；同时最多 8 个搜索，范围最大 4 MiB。找 NES 的 RAM 变量用 space 为 cpu、address 为 0、length 为 2048。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "start",
        "filter",
        "list",
        "close"
      ],
      "description": "操作"
    },
    "id": {
      "type": "integer",
      "minimum": 1,
      "description": "filter、list、close 的搜索编号（start 返回）"
    },
    "space": {
      "type": "string",
      "description": "start 的内存空间，默认 cpu；emu_inspect 的 spaces 列出全部"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "start 的范围起始地址，默认 0"
    },
    "length": {
      "type": "integer",
      "minimum": 1,
      "maximum": 4194304,
      "description": "start 的范围字节数，默认到空间末尾"
    },
    "width": {
      "type": "integer",
      "enum": [
        1,
        2,
        4
      ],
      "description": "start 的数值字节宽度，默认 1"
    },
    "signed": {
      "type": "boolean",
      "description": "start：按有符号数比较，默认 false"
    },
    "bigEndian": {
      "type": "boolean",
      "description": "start：多字节数值高位在前，默认 false"
    },
    "compare": {
      "type": "string",
      "enum": [
        "any",
        "equal",
        "notEqual",
        "greater",
        "greaterEqual",
        "less",
        "lessEqual",
        "changed",
        "unchanged",
        "increased",
        "decreased"
      ],
      "description": "start 与 filter 的比较方式（start 只能用 any 与与值比较的几种），默认 any"
    },
    "value": {
      "type": "integer",
      "description": "compare 要比较的值"
    },
    "offset": {
      "type": "integer",
      "minimum": 0,
      "description": "list 从第几个地址起，默认 0"
    },
    "limit": {
      "type": "integer",
      "minimum": 1,
      "maximum": 1000,
      "description": "list 最多列几个，默认 100"
    }
  },
  "required": [
    "action"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_CHEAT{
    "emu_cheat",
    R"DESC(金手指。金手指按游戏（机型加卡带）保存，同一个游戏再开机时自动恢复，与 Ember 里“机器→金手指”窗口里的是同一张表。action：add 添加（kind 为 freeze：每帧完成后把 CPU 总线上这个 RAM 地址写回 value，value 占 width 个字节（1、2、4，默认 1，低位在前），要 address 与 value；kind 为 patch：读到这个地址时换成 value，可给 compare，ROM 或 RAM 地址都行，Game Genie 类；也可以只给 code：NES 的 Game Genie 码 6 或 8 个字母（补丁），或 AAAA:VV、AAAA:VVVV、AAAA:VVVVVVVV（十六进制，冻结，位数决定字节数）、AAAA?CC:VV（带比较值的补丁），由 Ember 解码）、list 列出（结果里的 masterEnabled 是总开关）、enable 与 disable 启用与停用（要 id）、remove 删除（要 id）、clear 全部删除、decode 只解码不添加（要 code，返回种类、地址、值、字节数与比较值）。一个游戏最多 64 项；添加要机器通电，冻结靠机器运行（emu_run 或自由运行）生效；用户在 Ember 里关了“启用金手指”总开关时都不起作用。freeze 只能用于 RAM 地址，找地址先用 emu_search。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "add",
        "list",
        "enable",
        "disable",
        "remove",
        "clear",
        "decode"
      ],
      "description": "操作，默认 list"
    },
    "kind": {
      "type": "string",
      "enum": [
        "freeze",
        "patch"
      ],
      "description": "add 的种类，默认 freeze；给了 code 时不要给"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "add 的 CPU 总线地址：整数，或十六进制文字如 \"$0075\"；给了 code 时不要给"
    },
    "value": {
      "type": "integer",
      "minimum": 0,
      "maximum": 4294967295,
      "description": "add 写回或替换成的值；给了 code 时不要给"
    },
    "width": {
      "type": "integer",
      "minimum": 1,
      "maximum": 4,
      "description": "add freeze 的值占几个字节，默认 1；patch 只能是 1；给了 code 时不要给"
    },
    "compare": {
      "type": "integer",
      "minimum": 0,
      "maximum": 255,
      "description": "add patch 的比较值：设备本来给出的值等于它才替换；给了 code 时不要给"
    },
    "code": {
      "type": "string",
      "maxLength": 32,
      "description": "add 或 decode 的金手指码：Game Genie 码（字母表 APZLGITYEOXUKSVN，大小写与短横线不论）、AAAA:VV、AAAA:VVVV、AAAA:VVVVVVVV、AAAA?CC:VV"
    },
    "name": {
      "type": "string",
      "maxLength": 64,
      "description": "add 的名称，只用来显示"
    },
    "id": {
      "type": "integer",
      "minimum": 1,
      "description": "enable、disable、remove 的金手指编号"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_MEMORY{
    "emu_memory",
    R"DESC(内存的批量操作（读写少量字节用 emu_inspect）。action：find 找字节序列（给 hex，如 "A9 42 ?? 85"，?? 表示任意字节；或给 text 找文字；可给 space、address、length、limit，返回匹配地址与总数）、dump 把一段内存写成调试输出目录下的文件（要 file；返回完整路径）、load 把调试输出目录下的文件写进内存（要 file；写法与限制同 emu_inspect 的 write）、fill 用 value 填满一段内存（要 address、length、value，length 最多 1048576）、snapshot 记下一段内存当前的内容（要 name；最多 8 个，每个最多 1 MiB，同名覆盖）、diff 把一段内存现在的内容与快照比较（要 name；列出变了的地址与新旧值，update 为 true 时把快照换成现在的内容）。搜索变量地址用 emu_search，那里的快照保存在 Ember 里；这里的 snapshot 与 diff 适合比较一小段内存（如角色属性表）。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "find",
        "dump",
        "load",
        "fill",
        "snapshot",
        "diff"
      ],
      "description": "操作"
    },
    "space": {
      "type": "string",
      "description": "内存空间，默认 cpu"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "起始地址，默认 0"
    },
    "length": {
      "type": "integer",
      "minimum": 1,
      "maximum": 16777216,
      "description": "字节数；find 与 dump 默认到空间末尾，snapshot 与 diff 必填（最多 1048576）"
    },
    "hex": {
      "type": "string",
      "maxLength": 1024,
      "description": "find 要找的字节，十六进制，空格隔开，?? 表示任意字节"
    },
    "text": {
      "type": "string",
      "maxLength": 256,
      "description": "find 要找的 ASCII 文字"
    },
    "limit": {
      "type": "integer",
      "minimum": 1,
      "maximum": 1000,
      "description": "find 与 diff 最多列几个，默认 100"
    },
    "file": {
      "type": "string",
      "maxLength": 100,
      "description": "dump 与 load 的文件名，不含目录，在调试输出目录"
    },
    "value": {
      "type": "integer",
      "minimum": 0,
      "maximum": 255,
      "description": "fill 的字节值"
    },
    "name": {
      "type": "string",
      "maxLength": 64,
      "description": "snapshot 与 diff 的快照名"
    },
    "update": {
      "type": "boolean",
      "description": "diff 之后把快照换成现在的内容，默认 false"
    }
  },
  "required": [
    "action"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_ACCESS{
    "emu_access",
    R"DESC(访问记录（找“谁读写了这个变量”）：记下机器运行与单步时，哪条指令读写了范围里的地址，同一条指令的同一种访问合并成一项，不用停机。action：start 开始（要 address，可给 endAddress 表示范围，reads、writes 选记读还是记写，maxEntries 条目上限）、get 读内容（按访问次数从大到小，每项有方向、指令地址 pc、访问过的地址范围、次数、最近的值）、stop 停止（内容保留到下一次 start）。典型用法：start 对生命值地址，emu_run 让生命值变化，get 看哪条指令在写它，再用 emu_inspect 的 disassemble 看那条指令周围的代码。同一时间只有一项访问记录，属于当前的机器。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "start",
        "get",
        "stop"
      ],
      "description": "操作，默认 get"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "start 的范围第一个地址"
    },
    "endAddress": {
      "type": [
        "string",
        "integer"
      ],
      "description": "start 的范围最后一个地址（含），省略时只有 address 一个"
    },
    "reads": {
      "type": "boolean",
      "description": "start 是否记读，默认 true"
    },
    "writes": {
      "type": "boolean",
      "description": "start 是否记写，默认 true"
    },
    "maxEntries": {
      "type": "integer",
      "minimum": 1,
      "maximum": 65536,
      "description": "start 最多保留的条目数，默认 1024"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_EVAL{
    "emu_eval",
    R"DESC(现在求表达式的值，不改变机器：写法同 emu_break 的 condition（数值 $C000 或十进制；变量 a、x、y、sp、pc、p、cycles、frame、scanline、dot；[地址] 读一个字节，{地址} 读 16 位小端；运算符同 C）。给 expressions 数组一次求多个，某个写错不影响其余的。返回每个表达式的值（十进制与十六进制）或错误原因。适合核对内存里的指针、计数、状态组合，如 {$0075} + 1 或 [$0010] & $0F。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "expressions": {
      "type": "array",
      "items": {
        "type": "string",
        "minLength": 1,
        "maxLength": 256
      },
      "minItems": 1,
      "maxItems": 64,
      "description": "要求值的表达式"
    }
  },
  "required": [
    "expressions"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_WATCH{
    "emu_watch",
    R"DESC(监视表达式：记住一组表达式，每次 list 时一起求值，并标出与上一次 list 相比变了的。action：add 添加（要 expression，可给 name；最多 32 个）、list 求值并列出（默认）、remove 删除（要 id）、clear 全部删除。表达式写法同 emu_eval。监视项只记在这次连接的工具里，不随机器保存；想让机器在某个值出现时自动停下，用 emu_break 的 condition。典型用法：add 几个关心的变量，然后 emu_run 一小段、list，看哪些变了。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "add",
        "list",
        "remove",
        "clear"
      ],
      "description": "操作，默认 list"
    },
    "expression": {
      "type": "string",
      "minLength": 1,
      "maxLength": 256,
      "description": "add 的表达式"
    },
    "name": {
      "type": "string",
      "maxLength": 64,
      "description": "add 的名称，只用来显示"
    },
    "id": {
      "type": "integer",
      "minimum": 1,
      "description": "remove 的监视项编号"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_PPU{
    "emu_ppu",
    R"DESC(把 PPU 的内容画成图片查看（研究画面为什么不对、找精灵与图块用）。view：patternTables 两个图案表并排（256×128，用 palette 0 到 7 号调色板上色，0 到 3 背景、 4 到 7 精灵）、nameTables 四个名称表 2×2 排列（512×480，按属性表上色，背景用当前 $2000 选的图案表）、sprites 64 个精灵排成 8×8 的格子（附每个精灵的位置、图块号、调色板、优先级与翻转）、palette 32 个调色板项（附颜色号与 RGB）。图片直接返回，也可以用 file 存到调试输出目录。只支持 FC 结构的 PPU（经典 FC、各 FC 兼容的学习机；学习机的 6576 显示模式与苹果机型不支持），机器要通电。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "view": {
      "type": "string",
      "enum": [
        "patternTables",
        "nameTables",
        "sprites",
        "palette"
      ],
      "description": "视图"
    },
    "palette": {
      "type": "integer",
      "minimum": 0,
      "maximum": 7,
      "description": "patternTables 用的调色板号，默认 0"
    },
    "scale": {
      "type": "integer",
      "minimum": 1,
      "maximum": 8,
      "description": "整数放大倍数，默认按视图自动选"
    },
    "file": {
      "type": "string",
      "maxLength": 100,
      "description": "把 PNG 也存到调试输出目录下的这个文件（文件名，不含目录）"
    },
    "inline": {
      "type": "boolean",
      "description": "是否把图片直接返回，默认 true；给了 file 只想存文件时设为 false"
    }
  },
  "required": [
    "view"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_AUDIO{
    "emu_audio",
    R"DESC(声音研究。action：channels 查看各声道现在的状态（是否在发声、定时器周期、输出电平、是否被静音）、mute 按名字静音声道（channels 给要静音的声道名数组，其余的发声；空数组恢复全部发声）、record 开始录机器输出的声音（可给 maxSeconds，默认 30；从下一帧起运行或单步产生的声音都记，不需要声音设备，用 emu_run 跑一段就能录）、stop 结束录音并写成调试输出目录下的 WAV 文件（要 file，返回完整路径、采样率、采样数）。声道名：pulse1、pulse2（方波）、triangle（三角波）、noise（噪声）、dmc（采样）。只有经典 FC 的 APU（经典 FC 与带 APU 的学习机）有 channels 与 mute；录音对所有机型都有效。静音不保存，装入新卡带或整机重新开机后恢复。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "channels",
        "mute",
        "record",
        "stop"
      ],
      "description": "操作，默认 channels"
    },
    "channels": {
      "type": "array",
      "items": {
        "type": "string",
        "enum": [
          "pulse1",
          "pulse2",
          "triangle",
          "noise",
          "dmc"
        ]
      },
      "description": "mute 要静音的声道名，空数组恢复全部发声"
    },
    "maxSeconds": {
      "type": "integer",
      "minimum": 1,
      "maximum": 600,
      "description": "record 最长录多少秒，默认 30"
    },
    "file": {
      "type": "string",
      "maxLength": 100,
      "description": "stop 保存 WAV 的文件名，不含目录，在调试输出目录"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_SYMBOLS{
    "emu_symbols",
    R"DESC(符号表（把地址显示成名字）。action：load 从文件载入符号（要 file，绝对路径，不检查是否在工作区里；format 为 auto（默认，按内容判断）、dbg（cc65 的 .dbg 调试信息，在 FC Dev 项目的 build/obj/目标/程序名/程序名.dbg）、vice（ld65 -Ln 输出的标号文件，形如 al 00C000 .main）、text（每行一个名字与地址，如 main = $C000 或 $C000 main）；replace 为 false 时追加而不是换掉）、find 按名字查找（query 是名字里要含的文字，不分大小写；省略列出全部；可给 limit）、resolve 把地址解析成符号（给 address，可给 maxOffset；返回“name+偏移”）、disasm 反汇编并把标号和操作数里的地址换成符号名（要 address，可给 count，默认 16）、clear 清空。符号表不属于某个机器，装入新程序后仍然保留，记得换载新程序的符号；最多 200000 个。符号只对 CPU 总线地址有效，分页的卡带上不同 bank 里同一地址的符号会重叠。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "load",
        "find",
        "resolve",
        "disasm",
        "clear"
      ],
      "description": "操作，默认 find"
    },
    "file": {
      "type": "string",
      "description": "load 的符号文件绝对路径"
    },
    "format": {
      "type": "string",
      "enum": [
        "auto",
        "dbg",
        "vice",
        "text"
      ],
      "description": "load 的格式，默认 auto"
    },
    "replace": {
      "type": "boolean",
      "description": "load：是否先清空再放入，默认 true"
    },
    "query": {
      "type": "string",
      "maxLength": 128,
      "description": "find 要查的名字片段"
    },
    "limit": {
      "type": "integer",
      "minimum": 1,
      "maximum": 1000,
      "description": "find 最多列几个，默认 100"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "resolve 与 disasm 的 CPU 地址：整数，或十六进制文字如 \"$C000\""
    },
    "maxOffset": {
      "type": "integer",
      "minimum": 0,
      "maximum": 65535,
      "description": "resolve 允许的最大偏移，默认 255"
    },
    "count": {
      "type": "integer",
      "minimum": 1,
      "maximum": 256,
      "description": "disasm 的指令条数，默认 16"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_MAP{
    "emu_map",
    R"DESC(地址映射：把 CPU 或 PPU 总线上的地址列成“哪一段是 RAM、ROM、寄存器、镜像、没有设备”，并写明每段在哪块存储区里、偏移是多少（卡带的 bank 现在映射到哪里一目了然，用来给反汇编定位 ROM 里的真实位置）。space 默认 cpu，可给 address、length 限定范围；granularity 是采样间隔（必须是 2 的幂，默认 256，想看寄存器的细节用 1、范围就别太大，点数最多 16384）。机器要通电。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "space": {
      "type": "string",
      "enum": [
        "cpu",
        "ppu"
      ],
      "description": "总线，默认 cpu"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "起始地址，默认 0"
    },
    "length": {
      "type": "integer",
      "minimum": 1,
      "maximum": 65536,
      "description": "字节数，默认到总线末尾"
    },
    "granularity": {
      "type": "integer",
      "minimum": 1,
      "maximum": 4096,
      "description": "采样间隔，2 的幂，默认 256"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_MOVIE{
    "emu_movie",
    R"DESC(输入录像：把一段时间里送入机器的键盘、鼠标、游戏手柄事件与直接设置的手柄按键（包括 emu_input 的输入）按帧号记下来，之后可以原样回放，用来重现一个操作过程或错误。action 为 record（开始录制，restart 为 true 时先硬复位，录像从开机后的第 0 帧起）、stop（结束录制，录下的输入保存在内存里；或结束回放）、play（回放内存里的录像，restart 为 true 时先硬复位）、status（现状，默认）、save（把内存里的录像存成调试输出目录下名为 file 的 JSON 文件）、load（读调试输出目录下名为 file 的录像文件）。帧号从开始录制或回放那一刻算起；要得到一样的结果，录制和回放都用 restart 从硬复位开始，并保持卡带、手柄绑定与机器选项不变。回放的输入同样经手柄绑定，机器要自己运行（emu_run 或继续）才会走帧；回放完最后一帧后自动结束。通电、硬复位、断电、换卡带与读存档会结束录制和回放。一段录像最多 2000000 条记录。返回 mode（idle、recording、playing）、frame（已经过的帧数）、events（记录数）、frames（录像的帧数）、stored（内存里有没有录像）。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "record",
        "stop",
        "play",
        "status",
        "save",
        "load"
      ],
      "description": "操作，默认 status"
    },
    "restart": {
      "type": "boolean",
      "description": "record、play 先硬复位再开始，默认 false"
    },
    "file": {
      "type": "string",
      "minLength": 1,
      "maxLength": 100,
      "description": "调试输出目录下的文件名，只能含字母、数字、点、下划线、短横线与空格，建议以 .json 结尾；save、load 要给"
    }
  },
  "additionalProperties": false
})JSON"};

}  // namespace ember::infra::debug
