/*
 * ------------------------------------------------------------------------
 * 名称：cheat-code.hpp
 * 说明：金手指码的解析：Game Genie 码，以及十六进制的“地址:值”与“地址?比较值:值”。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：写法：
 *         Game Genie：6 或 8 个字母（见 game-genie.hpp），补丁；
 *         AAAA:VV、AAAA:VVVV、AAAA:VVVVVVVV：把 CPU 地址 AAAA 起的 1、2、4 个字节冻结成这个值，
 *           多字节的值按写法的顺序读成一个数（低位在前存放）；
 *         AAAA?CC:VV：补丁，设备本来的值等于 CC 才换成 VV；AAAA?:VV 是不比较的补丁。
 *       十六进制数可以带 $ 或 0x 前缀，大小写不论，首尾的空白忽略。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <optional>
#include <string_view>

#include "contracts/cheats/cheat-service.hpp"

namespace ember::logic::cheats {

/**
 * 解析一个金手指码。
 * @return 码不合格时为空。
 */
[[nodiscard]] std::optional<contracts::cheats::DecodedCheatCode> parseCheatCode(std::string_view text);

}  // namespace ember::logic::cheats
