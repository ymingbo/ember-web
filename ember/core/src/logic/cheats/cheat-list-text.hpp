/*
 * ------------------------------------------------------------------------
 * 名称：cheat-list-text.hpp
 * 说明：金手指文本清单的解析：每行一个金手指码，码后面可以跟名称。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：码的写法见 cheat-code.hpp；空行、以 #、; 或 // 开头的行忽略；
 *       名称取码之后的全部文字（首尾空白去掉，最多 64 个字节，不截断 UTF-8 字符）；
 *       不能解析的行不报错，只计数。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include "contracts/cheats/cheat-service.hpp"

namespace ember::logic::cheats {

/** 一份文本清单解析的结果。 */
struct ParsedCheatList {
  /** 解析出来的金手指，按行的顺序。 */
  std::vector<contracts::cheats::CheatSpec> specs;
  /** 不能解析而跳过的行数。 */
  std::size_t invalid{0};
};

/** 解析一份文本清单（行尾 \n 或 \r\n，可以有 UTF-8 的文件头标记）。 */
[[nodiscard]] ParsedCheatList parseCheatList(std::string_view text);

/** 名称的最大字节数。 */
inline constexpr std::size_t kCheatNameLimit = 64;

/** 把名称截到 kCheatNameLimit 个字节以内，不截断 UTF-8 字符。 */
[[nodiscard]] std::string_view limitCheatName(std::string_view name);

}  // namespace ember::logic::cheats
