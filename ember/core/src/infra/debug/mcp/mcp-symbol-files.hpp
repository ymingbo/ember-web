/*
 * ------------------------------------------------------------------------
 * 名称：mcp-symbol-files.hpp
 * 说明：符号文件的解析：cc65 的 .dbg 调试信息、
 *       VICE 风格的标号文件（ld65 -Ln 输出）、以及“名字与地址”的通用文本，换成符号列表。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：纯文本处理；文件内容是不可信输入，逐行容错，认不出的行跳过，地址超过 $FFFF 的符号丢弃。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ember::infra::debug {

/** 文件里的一个符号。 */
struct ParsedSymbol {
  std::string name;
  std::uint32_t address{0};
};

/** 解析的结果。 */
struct ParsedSymbols {
  /** 实际用的格式：dbg、vice、text。 */
  std::string format;
  std::vector<ParsedSymbol> symbols;
  /** 认不出而跳过的非空行数。 */
  std::size_t skipped{0};
};

/**
 * 解析符号文件的内容。
 * @param format auto（按内容判断）、dbg、vice、text。
 */
[[nodiscard]] ParsedSymbols parseSymbolFile(std::string_view content, std::string_view format);

}  // namespace ember::infra::debug
