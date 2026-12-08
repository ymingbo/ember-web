/*
 * ------------------------------------------------------------------------
 * 名称：devices-error.hpp
 * 说明：devices 模块的错误码：接入设置不合格、声音设备枚举失败，经 shared::CoreError 抛出，说明面向用户。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：错误码以模块名 devices 开头。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string_view>

namespace ember::contracts::devices {

/** 接入设置不合格：标识或名称为空，或超过长度上限。 */
inline constexpr std::string_view ERROR_INVALID_ATTACHMENT = "devices.invalidAttachment";
/** 无法列出系统里的声音设备。 */
inline constexpr std::string_view ERROR_ENUMERATION_FAILED = "devices.enumerationFailed";

}  // namespace ember::contracts::devices
