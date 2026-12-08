/*
 * ------------------------------------------------------------------------
 * 名称：input-error.hpp
 * 说明：input 契约：错误码。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：错误码以模块名 input 开头，取值与 schema/input.schema.json 登记的一致。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string_view>

namespace ember::contracts::input {

/** 没有开机，或主机没有这个手柄口。 */
inline constexpr std::string_view ERROR_INVALID_PORT = "input.invalidPort";

/** 手柄绑定不合格：槽位数不对、同一个键或同一个物理键绑定了多次等。 */
inline constexpr std::string_view ERROR_INVALID_BINDINGS = "input.invalidBindings";

/**
 * 没有开机，或当前机器的键盘不属于机器（经典 FC 没有接入 Family BASIC 键盘），文字没有地方可敲。
 */
inline constexpr std::string_view ERROR_NO_KEYBOARD = "input.noKeyboard";

}  // namespace ember::contracts::input
