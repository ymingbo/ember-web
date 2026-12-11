/*
 * ------------------------------------------------------------------------
 * 名称：cheat-rules.hpp
 * 说明：金手指内容的检查：字节数、值的范围、比较值与地址范围。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：只检查内容本身，不检查地址在主机里是不是 RAM 或 ROM（那要问主机，由金手指服务做）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "contracts/cheats/cheat-service.hpp"

namespace ember::logic::cheats {

/** 字节数能表示的最大值。 */
[[nodiscard]] std::uint32_t maxCheatValue(unsigned width);

/** 金手指码最多保存的字节数。 */
inline constexpr std::size_t kCheatCodeLimit = 32;

/** 把名称与码截到上限以内（名称不截断 UTF-8 字符），来自文件的内容都要先过这一步。 */
void normalizeCheatSpec(contracts::cheats::CheatSpec& spec);

/**
 * 检查一项金手指的内容。
 * @return 不合格时返回原因（已翻译成界面语言），合格时为空。
 */
[[nodiscard]] std::optional<std::string> checkCheatSpec(const contracts::cheats::CheatSpec& spec);

/** 两项金手指是不是同一个效果（种类、地址、值、字节数与比较值都相同）。 */
[[nodiscard]] bool sameCheat(const contracts::cheats::CheatSpec& left, const contracts::cheats::CheatSpec& right);

}  // namespace ember::logic::cheats
