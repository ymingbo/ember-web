/*
 * ------------------------------------------------------------------------
 * 名称：mcp-disk-definitions.cpp
 * 说明：MCP 磁盘镜像文件工具的名称、说明与参数描述（emu_disk）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：说明是写给 AI 看的，写清用途、动作、参数与返回；
 *       参数描述的 JSON Schema 与 mcp-disk-tools.cpp
 *       读取的参数一致。
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-emulator-definitions.hpp"

namespace ember::infra::debug {

const McpToolDefinition TOOL_DISK{
    "emu_disk",
    R"DESC(磁盘镜像里的文件：不用启动机器就能看、取出、替换软盘镜像（img、ima、dsk、do、po、d13、vfd 等，FAT、DOS 3.3、ProDOS、Pascal、CP/M、金字塔 DOS）里的文件，用来给学习机、苹果 II 的程序做汉化、改文本、换字库、改存档。镜像用“相对媒体库目录的路径”指定，媒体库目录由用户在 Ember 界面里设置（没有设置时返回 filemanager.noRoot，请让用户先设置）。action 为：images（默认，列出媒体库某个文件夹里的子文件夹与文件，directory 是相对目录的文件夹路径，省略为目录本身；看到 kind 为 floppy 的就是软盘镜像）、list（列出镜像里一个文件夹 directory 的条目，省略为根目录；返回文件系统、总容量、剩余空间、每个条目的名称与大小、能不能改）、export（把镜像里的文件 entry 原样存成调试输出目录下名为 file 的文件，返回完整路径与字节数；接着用 emu_memory 或你自己的工具改它）、import（把调试输出目录下名为 file 的文件写进镜像的文件夹 directory，镜像里的名字是 name，replace 为 true 时先删除同名文件，用来替换原来的文件）、delete（删除条目 entry，文件夹连同里面的内容）、rename（给条目 entry 改成新名 name）、mkdir（在 directory 里新建文件夹 name，DOS 3.3 没有文件夹）、undo（撤销这个镜像里最近一次修改，只在核心运行期间有效）。路径 entry、directory 可以写成数组（["DIR","A.TXT"]），也可以写成用 / 分隔的文字（"DIR/A.TXT"）。名称规则按文件系统：FAT 是 8.3，DOS 3.3 最长 30 个字符，ProDOS 最长 15 个字符。修改立即生效：镜像插在软驱里（emu_floppy）时改的是软驱里的盘片并同时写回文件，所以机器里的程序能马上读到新内容；位流格式（nib、woz）与写保护的盘片只能看不能改。导出的文件大小最大 64 MB。)DESC",
    R"JSON({
  "type": "object",
  "properties": {
    "action": {
      "type": "string",
      "enum": [
        "images",
        "list",
        "export",
        "import",
        "delete",
        "rename",
        "mkdir",
        "undo"
      ],
      "description": "操作，默认 images"
    },
    "image": {
      "type": "string",
      "minLength": 1,
      "maxLength": 1024,
      "description": "镜像相对媒体库目录的路径，如 games/hello.dsk；除 images 外都要给"
    },
    "directory": {
      "type": [
        "string",
        "array"
      ],
      "items": {
        "type": "string"
      },
      "description": "images 时是媒体库里的文件夹路径；list、import、mkdir 时是镜像里的文件夹路径；省略为根目录"
    },
    "entry": {
      "type": [
        "string",
        "array"
      ],
      "items": {
        "type": "string"
      },
      "description": "镜像里的文件或文件夹路径；export、delete、rename 要给"
    },
    "name": {
      "type": "string",
      "minLength": 1,
      "maxLength": 255,
      "description": "import 写进镜像后的文件名、rename 的新名、mkdir 的文件夹名"
    },
    "file": {
      "type": "string",
      "minLength": 1,
      "maxLength": 100,
      "description": "调试输出目录下的文件名，只能含字母、数字、点、下划线、短横线与空格；export、import 要给"
    },
    "replace": {
      "type": "boolean",
      "description": "import 先删除同名文件，默认 false"
    }
  },
  "additionalProperties": false
})JSON"};

}  // namespace ember::infra::debug
