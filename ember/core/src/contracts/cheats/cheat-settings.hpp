/*
 * ------------------------------------------------------------------------
 * 名称：cheat-settings.hpp
 * 说明：金手指的首选项：设置项标识与所属分组。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：设置项由 cheats 模块登记；界面的“启用金手指”菜单项读写它。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string_view>

namespace ember::contracts::cheats::setting {

/** 首选项分组：金手指。 */
inline constexpr std::string_view SETTING_GROUP = "cheats";

/** 金手指的总开关（开关，默认开启）：关着时全部金手指都不起作用。 */
inline constexpr std::string_view SETTING_ENABLED = "cheats.enabled";

}  // namespace ember::contracts::cheats::setting
