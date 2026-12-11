/*
 * ------------------------------------------------------------------------
 * 名称：mcp-emulator-definitions.cpp
 * 说明：MCP 模拟器工具的定义，见 mcp-emulator-definitions.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-emulator-definitions.hpp"

namespace ember::infra::debug {

const McpToolDefinition TOOL_RUN{
    "emu_run",
    R"DESC(不限速地按授权量运行后暂停，等运行结束再返回：停止原因（completed 完成、breakpoint 命中断点、interrupted、powerOff、error）、实际帧数与周期数（按 cycles、instructions、scanlines 授权时还有实际指令条数 instructions）、CPU 状态（pc、a、x、y、sp、status、cycles）。授权量 frames（帧数，默认 60）、cycles（至少这么多 CPU 周期）、instructions（这么多条指令）、scanlines（PPU 扫描线推进这么多行）只能给一个；按周期、指令、扫描线运行可以不用设断点就停在某个精确位置附近。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "frames": {
      "type": "integer",
      "minimum": 1,
      "maximum": 10000000,
      "description": "要运行的帧数，默认 60（不给 cycles、instructions、scanlines 时）"
    },
    "cycles": {
      "type": "integer",
      "minimum": 1,
      "maximum": 100000000000,
      "description": "要运行的 CPU 周期数（指令不被打断，实际可能多几个）"
    },
    "instructions": {
      "type": "integer",
      "minimum": 1,
      "maximum": 100000000000,
      "description": "要运行的指令条数"
    },
    "scanlines": {
      "type": "integer",
      "minimum": 1,
      "maximum": 1000000000,
      "description": "PPU 扫描线推进的行数"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_STEP{
    "emu_step",
    R"DESC(先暂停，再按单位运行指定数量后保持暂停：instruction（默认）、cycle、scanline、frame。返回实际执行的指令数、周期数、停下时的 pc 与 CPU 状态。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "unit": {
      "type": "string",
      "enum": [
        "instruction",
        "cycle",
        "scanline",
        "frame"
      ],
      "description": "单位，默认 instruction"
    },
    "count": {
      "type": "integer",
      "minimum": 1,
      "maximum": 100000,
      "description": "数量，默认 1"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_BREAK{
    "emu_break",
    R"DESC(断点：action 为 add（要 kind；execute、read、write 还要 address，可加 endAddress 表示范围；可加 condition 条件表达式）、list（每项含 enabled、condition、hits）、remove（要 id）、clear、enable 与 disable（要 id，禁用的断点保留但不触发）、update（要 id 与 condition，空字符串表示去掉条件）；返回当前全部断点。kind：execute 在执行这个地址的指令之前停下；read、write 在访问这个范围里的地址的那条指令执行完后停下；irq、nmi、brk 在 CPU 响应这种中断之后、处理程序的第一条指令执行之前停下；reset 在上电或复位之后、第一条指令执行之前停下（这四种不给 address）。condition 在地址满足后再求值，结果为 0 就不停：数值写 $C000 或十进制；变量 a、x、y、sp、pc、p、cycles、frame、scanline、dot，读写断点还有 address、value、write；[地址] 读一个字节，{地址} 读 16 位；运算符同 C。例：a == $40 && [$10] != 0。命中后 emu_run 的 stopped 为 breakpoint。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "add",
        "list",
        "remove",
        "clear",
        "enable",
        "disable",
        "update"
      ],
      "description": "操作，默认 list"
    },
    "kind": {
      "type": "string",
      "enum": [
        "execute",
        "read",
        "write",
        "irq",
        "nmi",
        "brk",
        "reset"
      ],
      "description": "add 的断点种类"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "add 的地址（execute、read、write 必填）：整数，或十六进制文字如 \"$C000\""
    },
    "endAddress": {
      "type": [
        "string",
        "integer"
      ],
      "description": "范围的最后一个地址（含）；省略时只有 address 一个"
    },
    "condition": {
      "type": "string",
      "maxLength": 256,
      "description": "add 与 update 的条件表达式；update 给空字符串表示去掉条件"
    },
    "id": {
      "type": "integer",
      "minimum": 1,
      "description": "remove、enable、disable、update 的断点编号"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_INSPECT{
    "emu_inspect",
    R"DESC(检查或修改模拟器：what 为 state（读寄存器与状态，module 可选 cpu、ppu 等）、memory（读内存，space 默认 cpu，address、length ≤ 4096，返回十六进制视图）、disassemble（从 address 反汇编 count 条指令，只用于核对）、resolve（space 取 cpu 或 ppu，解析地址落在哪块存储区的哪个偏移，用于确定 bank 布局）、spaces（列出全部内存空间）、write（写内存，要 address 与 bytes）、setState（修改 CPU 寄存器，fields 是 [{ name, value }]）、callStack（调用栈，最里层的在前；Ember 在机器运行时跟踪 JSR 与中断，显示调用位置、入口、返回地址与栈指针）、palette（当前 64 个调色板颜色的 RGB，已计入黑白与强调色设置）。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "what": {
      "type": "string",
      "enum": [
        "state",
        "memory",
        "disassemble",
        "resolve",
        "spaces",
        "write",
        "setState",
        "callStack",
        "palette"
      ],
      "description": "检查什么"
    },
    "space": {
      "type": "string",
      "minLength": 1,
      "description": "内存空间，默认 cpu；见 spaces"
    },
    "module": {
      "type": "string",
      "minLength": 1,
      "description": "state 与 setState 的模块，如 cpu、ppu、mapper"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "地址：整数，或十六进制文字如 \"$C000\""
    },
    "length": {
      "type": "integer",
      "minimum": 1,
      "maximum": 4096,
      "description": "memory 的字节数，默认 64"
    },
    "count": {
      "type": "integer",
      "minimum": 1,
      "maximum": 256,
      "description": "disassemble 的指令条数，默认 16"
    },
    "bytes": {
      "type": "array",
      "items": {
        "type": "integer",
        "minimum": 0,
        "maximum": 255
      },
      "minItems": 1,
      "description": "write 要写入的字节"
    },
    "fields": {
      "type": "array",
      "minItems": 1,
      "items": {
        "type": "object",
        "required": [
          "name",
          "value"
        ],
        "properties": {
          "name": {
            "type": "string"
          },
          "value": {
            "type": "integer"
          }
        }
      },
      "description": "setState 要修改的状态项，如 [{ \"name\": \"pc\", \"value\": 49152 }]"
    }
  },
  "required": [
    "what"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_SCREEN{
    "emu_screen",
    R"DESC(截取最近一帧画面（暂停与断电后也有上一帧），作为图像返回。给 file（文件名，不含目录）时同时把 PNG 保存到 Ember 的调试输出目录，结果里的 file 是完整路径；inline 为 false 时不返回图像，只返回尺寸与文件路径。当前 VS Code 不支持返回图像时，用 file 保存后再查看。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "file": {
      "type": "string",
      "minLength": 1,
      "description": "保存截图的文件名（PNG；不含目录，只能含字母、数字、点、下划线、短横线与空格），保存在 Ember 的调试输出目录"
    },
    "inline": {
      "type": "boolean",
      "description": "是否在结果里返回图像，默认 true"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_INPUT{
    "emu_input",
    R"DESC(给模拟器输入，按键与手柄会运行 downFrames 帧后松开再运行 upFrames 帧（机器要先载入并通电）。kind 为 key（code 取 KeyboardEvent.code 如 Enter、KeyA，action 取 tap 默认、down、up；或给 text 一次输入一段文字，按美式键盘布局逐字符点键，大写与 !@# 等符号自动按 Shift（金字塔与中华学习机 CEC-I 的键盘上电默认大写，字母的 Shift 相反：小写字母按 Shift），换行是回车，enter 为 true 时输完再按一次回车，text 的 downFrames 与 upFrames 默认都是 8）、pad（port 默认 0；buttons 是掩码 0 到 255，或按键名数组 a、b、select、start、up、down、left、right，同时按的键必须写在同一个 buttons 里，每次设置都会替换上一次的按键；hold 为 true 时只按下不松开，之后用 emu_run 运行，要松开时再设成空数组或 releaseAll；需要持续按住、组合按键或按键时长不同的动作（如跑动中起跳）用 sequence：数组，每项 { buttons, frames } 表示按住这些键运行这么多帧，按顺序执行，一次调用做完，最后自动松开，hold 为 true 时保持最后一段的按键；给了 sequence 就不能给 buttons，downFrames 与 upFrames 不起作用）、familyKeyboard（connected 接入或断开 Family BASIC 键盘）、releaseAll（松开全部按键与手柄）。返回里的 mode 是输入之后机器的运行模式（paused 暂停、running 运行），按键与手柄输入完会回到暂停。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "kind": {
      "type": "string",
      "enum": [
        "key",
        "pad",
        "familyKeyboard",
        "releaseAll"
      ],
      "description": "输入种类"
    },
    "code": {
      "type": "string",
      "minLength": 1,
      "description": "key 的物理键位（KeyboardEvent.code），与 text 只能给一个"
    },
    "text": {
      "type": "string",
      "minLength": 1,
      "description": "key 要输入的一段文字（美式键盘布局，字母的大小写按机型的键盘默认状态处理），与 code 只能给一个；downFrames、upFrames 对每个字符生效，默认都是 8"
    },
    "enter": {
      "type": "boolean",
      "description": "text 输完后再按一次回车"
    },
    "action": {
      "type": "string",
      "enum": [
        "tap",
        "down",
        "up"
      ],
      "description": "key 的动作，默认 tap"
    },
    "port": {
      "type": "integer",
      "minimum": 0,
      "maximum": 7,
      "description": "pad 的手柄口，默认 0"
    },
    "buttons": {
      "type": [
        "integer",
        "array"
      ],
      "items": {
        "type": "string"
      },
      "description": "pad 的按键：掩码，或按键名数组；与 sequence 只能给一个"
    },
    "sequence": {
      "type": "array",
      "minItems": 1,
      "maxItems": 64,
      "items": {
        "type": "object",
        "properties": {
          "buttons": {
            "type": [
              "integer",
              "array"
            ],
            "items": {
              "type": "string"
            },
            "description": "这一段按住的按键：掩码，或按键名数组；空数组表示全部松开"
          },
          "frames": {
            "type": "integer",
            "minimum": 1,
            "maximum": 600,
            "description": "这一段运行的帧数"
          }
        },
        "required": [
          "buttons",
          "frames"
        ],
        "additionalProperties": false
      },
      "description": "pad 的分段按键：按顺序按住每段的按键并运行指定帧数，最后松开（hold 为 true 时保持最后一段）；与 buttons 只能给一个，downFrames、upFrames 不起作用"
    },
    "hold": {
      "type": "boolean",
      "description": "pad 只按下不松开；与 sequence 一起用时保持最后一段的按键"
    },
    "downFrames": {
      "type": "integer",
      "minimum": 1,
      "maximum": 600,
      "description": "按下后运行的帧数，默认 8"
    },
    "upFrames": {
      "type": "integer",
      "minimum": 1,
      "maximum": 600,
      "description": "松开后运行的帧数，默认 4"
    },
    "connected": {
      "type": "boolean",
      "description": "familyKeyboard 是否接入，默认 true"
    }
  },
  "required": [
    "kind"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_RECORD{
    "emu_record",
    R"DESC(开始、读取与结束记录，结束时返回记录文件的路径，交给 disasm_import_record 导入。action 为 start、read 或 stop；kind 为 instruction（指令轨迹）、io（寄存器读写）、irq（中断）、cdl（代码数据日志）、callLog（调用记录：每次执行到 address 这条指令之前记一行，含寄存器与栈顶 stackBytes 个字节；stackBytes 至少 2 才能核实调用者）。同一时刻可以有多个记录，读取与结束跟踪、调用记录时给 id（只有一个时可省略）。跟踪开始时给 ring 为 true 即环形记录：行数满了丢弃最早的行继续记，适合长时间运行只看最近的轨迹；read 边记边读（不结束记录），从行号 from 起最多读 maxLines 行，返回的 total 是已产生的行数、oldest 是还留着的最早一行的行号，下次从 total 读起即只读新增的行。记录文件写在 Ember 的调试输出目录；file 只是文件名，不含目录。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "start",
        "read",
        "stop"
      ],
      "description": "开始、读取或结束（cdl 没有 read）"
    },
    "kind": {
      "type": "string",
      "enum": [
        "instruction",
        "io",
        "irq",
        "cdl",
        "callLog"
      ],
      "description": "记录种类"
    },
    "id": {
      "type": "integer",
      "minimum": 1,
      "description": "stop 与 read 的记录编号（start 返回的 id）"
    },
    "address": {
      "type": [
        "string",
        "integer"
      ],
      "description": "callLog 要记录的指令地址（子程序入口）：整数，或十六进制文字"
    },
    "stackBytes": {
      "type": "integer",
      "minimum": 0,
      "maximum": 32,
      "description": "callLog 每次记录栈顶的字节数，默认 0"
    },
    "ranges": {
      "type": "array",
      "maxItems": 4,
      "items": {
        "type": "object",
        "required": [
          "address",
          "length"
        ],
        "properties": {
          "address": {
            "type": "integer"
          },
          "length": {
            "type": "integer"
          }
        }
      },
      "description": "callLog 每次记录的内存段（最多 4 段）"
    },
    "skip": {
      "type": "array",
      "maxItems": 4,
      "items": {
        "type": "object",
        "required": [
          "address",
          "value"
        ],
        "properties": {
          "address": {
            "type": "integer"
          },
          "value": {
            "type": "integer"
          }
        }
      },
      "description": "callLog 的跳过条件（最多 4 项）：这个地址上的字节等于这个值时不记录"
    },
    "file": {
      "type": "string",
      "minLength": 1,
      "description": "记录文件名（不含目录），默认按种类与编号生成"
    },
    "maxLines": {
      "type": "integer",
      "minimum": 1,
      "maximum": 1000000,
      "description": "最多记录的行数，默认 100000"
    },
    "unique": {
      "type": "boolean",
      "description": "instruction 每个地址只记第一次"
    },
    "ring": {
      "type": "boolean",
      "description": "instruction、io、irq 开始时的环形记录：行数满了丢弃最早的行，默认 false"
    },
    "from": {
      "type": "integer",
      "minimum": 0,
      "description": "read 的第一行的行号，默认 0；早于还留着的最早一行时从最早一行读起"
    }
  },
  "required": [
    "action",
    "kind"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_PROFILE{
    "emu_profile",
    R"DESC(统计各子程序与中断处理程序占用的 CPU 周期，找出最耗时的代码。action 为 start（开始统计，机器运行时累计）、get（默认，读取当前结果，统计继续）、stop（结束并返回结果）。结果含统计期间的总周期数，以及每一项的调用次数、含子程序的周期数、不含子程序的周期数，按不含子程序的周期数从大到小排列；root 一项是不在任何子程序里的代码。)DESC",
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
      "description": "开始、读取或结束，默认 get"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_EVENTS{
    "emu_events",
    R"DESC(记录对 PPU 寄存器（$2000-$5FFF）、mapper 寄存器（$8000 以上的写）的读写，以及 IRQ、NMI、BRK 中断，每个事件带帧序号、扫描线与点，用来判断某个寄存器是在画面的哪一个位置被写的。action 为 start（开始记录，可给 maxEvents 指定保留的事件数，默认 65536，满了丢弃最早的）、get（默认，读取，可给 fromFrame 只读这一帧及以后的、maxEvents 限制读的个数）、stop（结束记录）。)DESC",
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
      "description": "开始、读取或结束，默认 get"
    },
    "maxEvents": {
      "type": "integer",
      "minimum": 1,
      "maximum": 1000000,
      "description": "start 保留的事件数，默认 65536；get 最多读的事件数，默认 20000"
    },
    "fromFrame": {
      "type": "integer",
      "minimum": 0,
      "description": "get 只读这个帧序号及以后的事件；省略时读全部"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_SPEED{
    "emu_speed",
    R"DESC(设置模拟器自由运行的速度与声音方式（不影响 emu_run 与 emu_step）。percent 是相对真实速度的百分比（10 到 1000，100 恢复正常），max 为 true 时不限速，两者给一个；速度不是 100% 或不限速时不输出声音。audio 为 real 按真实时间播放，fast 采样直接丢弃、设备静音，模拟器内部时序不变。至少给 percent、max、audio 之一；返回设置之后的 speed、maxSpeed 与 mode。设置不保存，每次启动都是 100% 与 real。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "percent": {
      "type": "integer",
      "minimum": 10,
      "maximum": 1000,
      "description": "速度百分比，如 50 是半速，200 是两倍速"
    },
    "max": {
      "type": "boolean",
      "description": "为 true 时不限速（最快）；不能与 percent 同时给"
    },
    "audio": {
      "type": "string",
      "enum": [
        "real",
        "fast"
      ],
      "description": "声音方式：real 按真实时间播放，fast 采样丢弃"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_STATUS{
    "emu_status",
    R"DESC(查看模拟器的运行状态，没有参数：power（off 断电、on 通电）、mode（paused 暂停、running 运行）、machine（主机型号，没有装入卡带或整机时没有）、romLabel（整机机型开机所用 ROM 的版本）、cartridge（当前卡带）、frame 与 cycles（自上电以来的帧数与 CPU 周期数）、speed 与 maxSpeed、mouse、keyboard 等。没有装入任何东西时用 emu_load 装入。)DESC",
    R"JSON({
  "type": "object",
  "properties": {},
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_LOAD{
    "emu_load",
    R"DESC(把程序装入模拟器并保持暂停，返回装入后的运行状态（同 emu_status）；已有的卡带与整机被替换，失败时原有的保持不变。卡带：给 file（NES 文件的绝对路径），powerOn 默认 true（装入后通电）。整机：给 machine（机型标识，如 sb2000、sb97、yuxing98、bbg1、cec1、apple2e），可加 firmware（BIOS 文件的绝对路径，开机只读这个文件，不复制进 Ember 的 ROM 目录，也不改机型选用的 ROM；不给时用“设置→机型与 ROM”里为这个机型选用的 ROM，没有时报 machines.noRom）、diskImage（放入 0 号软驱的磁盘镜像的绝对路径，卡带也可以给）。familyKeyboard 为 true 时先给经典 FC 接入 Family BASIC 键盘。给 preview 为 true 且给 file 时只解析 NES 文件头并预览匹配的 mapper 插件，不装入、不改变正在运行的程序：返回 header 与 match（匹配到的插件与主机型号）或 matchError（没有匹配的原因）。机型标识有 sb2000、sb97、bbg1、bbg98、pec9588、pec586、yuxingc、yuxingd、yuxing98、yuxingf、bung、cec1、cece、cec2000、apple2、apple2plus、apple2e、apple2ee。装入后机器是暂停的，进入 DOS 或运行程序用 emu_run 与 emu_input（text）操作。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "file": {
      "type": "string",
      "minLength": 1,
      "description": "卡带文件（NES 格式）的绝对路径；与 machine 二选一"
    },
    "machine": {
      "type": "string",
      "minLength": 1,
      "description": "整机机型标识，如 sb2000、yuxing98、cec1；与 file 二选一"
    },
    "firmware": {
      "type": "string",
      "minLength": 1,
      "description": "整机的固件（BIOS）文件的绝对路径，只能与 machine 一起给"
    },
    "diskImage": {
      "type": "string",
      "minLength": 1,
      "description": "放入 0 号软驱的磁盘镜像的绝对路径"
    },
    "familyKeyboard": {
      "type": "boolean",
      "description": "是否先给经典 FC 接入 Family BASIC 键盘"
    },
    "powerOn": {
      "type": "boolean",
      "description": "装入后是否通电，默认 true"
    },
    "preview": {
      "type": "boolean",
      "description": "为 true 时只预览 file 的文件头与匹配的插件，不装入；只能与 file 一起给"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_POWER{
    "emu_power",
    R"DESC(机器的电源与复位，返回操作之后的运行状态（同 emu_status）。action 为 on（通电并保持暂停，机器要先用 emu_load 装入程序）、off（断电，断电后运行模式回到暂停）、reset（复位，要 kind：soft 软复位、hard 硬复位）。软复位可以带 holdKeys（最多 4 个物理键位名，如 F8）：复位前先把这些键按下，复位后再保持 30 帧才松开，用来做学习机复位时的组合键（如中华学习机的 Ctrl+复位+TEST 自检）；硬复位不能带 holdKeys。复位不改变运行与暂停的模式，复位之后用 emu_run 运行。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "on",
        "off",
        "reset"
      ],
      "description": "通电、断电或复位"
    },
    "kind": {
      "type": "string",
      "enum": [
        "soft",
        "hard"
      ],
      "description": "reset 的种类：soft 软复位，hard 硬复位（帧号从头计）"
    },
    "holdKeys": {
      "type": "array",
      "maxItems": 4,
      "items": {
        "type": "string",
        "minLength": 1
      },
      "description": "软复位时先按住的物理键位名（KeyboardEvent.code，如 F8），最多 4 个"
    }
  },
  "required": [
    "action"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_STATE{
    "emu_state",
    R"DESC(存档与读档。action 为 save（把通电中机器的状态存成名为 name 的存档，只放在内存里，同名覆盖，最多 32 个）、load（把名为 name 的存档恢复到机器，运行与暂停的模式不变，帧号与周期数回到存档时的值）、export（把现在的状态存成调试输出目录下名为 file 的文件，格式与菜单“即时存档”的 .es 文件相同，返回文件的完整路径与字节数）、import（读调试输出目录下名为 file 的 .es 文件，规则同 load，文件必须是现在这个机型与卡带存的）。save、load、import 返回操作之后的运行状态（同 emu_status）。内存里的存档在装入程序或重新开机后作废，文件不会；目前支持经典 FC 的 NES 卡带（含声明了设备或监听磁带的卡带）和全部整机机型（含装了 Z80 卡或汉卡的苹果与中华学习机），机器没有通电、磁带机正在录音、软驱正在写盘时不能存档。存档里没有盘片与磁带的内容，只记着软驱里是哪一张盘（来源文件与大小）、磁带机里是哪一盘（文件）与它的位置、是否在播放：读档时不是存档时的那一份就自动从原来的文件放回去，文件读不出来或盘片文件大小变了就读档失败，报 states.incompatible；打印机进行中的页不存。读档失败（runtime.stateIncompatible 或 states.incompatible）时机器已断电，要用 emu_power 重新通电，或读另一个存档。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "save",
        "load",
        "export",
        "import"
      ],
      "description": "存档、读档、存成文件或读文件"
    },
    "name": {
      "type": "string",
      "minLength": 1,
      "maxLength": 64,
      "description": "存档名；save、load 要给"
    },
    "file": {
      "type": "string",
      "minLength": 1,
      "maxLength": 100,
      "description": "调试输出目录下的文件名，只能含字母、数字、点、下划线、短横线与空格，建议以 .es 结尾；export、import 要给"
    }
  },
  "required": [
    "action"
  ],
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_FLOPPY{
    "emu_floppy",
    R"DESC(软驱与盘片，返回驱动器的状态（有没有盘片、文件名、是否写保护、是否有未写回的修改、磁头位置、马达）。action 为 status（默认，列出各驱动器的状态）、insert（要 path，磁盘镜像的绝对路径；放入驱动器，替换已有的盘片，已有盘片有尚未写回的修改时先写回它的文件）、eject（取出盘片并丢弃镜像）、save（立即把镜像写回放入时的文件，学习机写盘后核心会自动写回，通常不必调用）、writeProtect（要 writeProtected，设置或取消盘片的写保护，写保护的盘片拒绝机器写入）。drive 是驱动器编号，默认 0（软驱 A），1 是软驱 B（只有带第二个软驱的机型接入）。软驱独立于主机，机器没有通电时也可以放入盘片。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "status",
        "insert",
        "eject",
        "save",
        "writeProtect"
      ],
      "description": "操作，默认 status"
    },
    "drive": {
      "type": "integer",
      "minimum": 0,
      "maximum": 3,
      "description": "驱动器编号，默认 0（软驱 A）"
    },
    "path": {
      "type": "string",
      "minLength": 1,
      "description": "insert 的磁盘镜像的绝对路径"
    },
    "writeProtected": {
      "type": "boolean",
      "description": "insert 时盘片是否写保护，默认 false；writeProtect 要给"
    }
  },
  "additionalProperties": false
})JSON"};

const McpToolDefinition TOOL_TAPE{
    "emu_tape",
    R"DESC(磁带机，返回磁带机的状态（有没有磁带、位置、是否在播放或录音、是否接在通电的主机上）。action 为 status（默认）、load（要 path，声音文件的绝对路径，m4a、mp3、wav 等都可以；放进磁带机当磁带，位置回到开头，替换已有的磁带）、play（开始播放，放完后再播放从头开始）、stop（停止播放或录音，录音停止时把录到的内容写完，录好的文件自动成为磁带）、eject（取出磁带，播放或录音时先停止）、record（要 path，保存录音的 WAV 文件的绝对路径，已有的文件被覆盖；放入空白磁带并开始录音）、seek（要 position，单位秒，定位到这个位置）。磁带机只在带磁带接口、已通电的机型上能播放与录音，没接上时报 media.tapeNotConnected。播放与录音要让机器运行，用 emu_run 推进。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "status",
        "load",
        "play",
        "stop",
        "eject",
        "record",
        "seek"
      ],
      "description": "操作，默认 status"
    },
    "path": {
      "type": "string",
      "minLength": 1,
      "description": "load 的声音文件，或 record 保存录音的 WAV 文件的绝对路径"
    },
    "position": {
      "type": "number",
      "minimum": 0,
      "description": "seek 的位置，单位秒"
    }
  },
  "additionalProperties": false
})JSON"};

}  // namespace ember::infra::debug
