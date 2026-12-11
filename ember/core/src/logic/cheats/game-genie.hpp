/*
 * ------------------------------------------------------------------------
 * 名称：game-genie.hpp
 * 说明：Game Genie 码的解码：6 或 8 个字母的码换成 CPU 地址、替换值与可选的比较值。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：这是 NES 上的 Game Genie 码（字母表 APZLGITYEOXUKSVN，
 *       每个字母 4 位），地址总在 $8000-$FFFF；
 *       6 个字母的码没有比较值，8 个字母的码带比较值，只有设备本来给出的值等于它才替换。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <optional>
#include <string_view>

#include "contracts/cheats/cheat-service.hpp"

namespace ember::logic::cheats {

/**
 * 解码一个 Game Genie 码；大小写不论，空格与短横线忽略。
 * @return 码不合格（长度不是 6 或 8、含不认识的字母）时为空。
 */
[[nodiscard]] std::optional<contracts::cheats::DecodedCheatCode> decodeGameGenie(std::string_view code);

}  // namespace ember::logic::cheats
