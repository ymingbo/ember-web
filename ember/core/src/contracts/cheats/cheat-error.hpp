/*
 * ------------------------------------------------------------------------
 * 名称：cheat-error.hpp
 * 说明：cheats 契约：错误码，取值与 schema/cheats.schema.json 登记的一致。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string_view>

namespace ember::contracts::cheats {

/** 还没有装入卡带或整机开机，没有游戏可以放金手指。 */
inline constexpr std::string_view ERROR_NO_MACHINE = "cheats.noMachine";
/** 主机没有通电。 */
inline constexpr std::string_view ERROR_NOT_POWERED = "cheats.notPowered";
/** 当前主机型号不支持（没有读补丁等调试扩展）。 */
inline constexpr std::string_view ERROR_UNSUPPORTED = "cheats.unsupported";
/** 金手指的参数不合格（地址不是 RAM、取值超出范围、字节数不对）。 */
inline constexpr std::string_view ERROR_INVALID_CHEAT = "cheats.invalidCheat";
/** 没有这个编号的金手指。 */
inline constexpr std::string_view ERROR_NO_CHEAT = "cheats.noCheat";
/** 金手指数量超过上限。 */
inline constexpr std::string_view ERROR_CHEAT_LIMIT = "cheats.cheatLimit";
/** 金手指码不能解码。 */
inline constexpr std::string_view ERROR_INVALID_CODE = "cheats.invalidCode";
/** 搜索的参数不合格（数值宽度、比较方式或值）。 */
inline constexpr std::string_view ERROR_INVALID_SEARCH = "cheats.invalidSearch";
/** 没有这个编号的搜索。 */
inline constexpr std::string_view ERROR_NO_SEARCH = "cheats.noSearch";
/** 同时进行的搜索超过上限。 */
inline constexpr std::string_view ERROR_SEARCH_LIMIT = "cheats.searchLimit";
/** 导入的文件不是金手指文件，或里面没有可用的内容。 */
inline constexpr std::string_view ERROR_INVALID_FILE = "cheats.invalidFile";
/** 无法读写文件。 */
inline constexpr std::string_view ERROR_FILE_FAILED = "cheats.fileFailed";

}  // namespace ember::contracts::cheats
