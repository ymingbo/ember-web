/*
 * ------------------------------------------------------------------------
 * 名称：state-error.hpp
 * 说明：states 契约：错误码，取值与 schema/states.schema.json 登记的一致。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string_view>

namespace ember::contracts::states {

/** 还没有装入卡带或开机，没有主机可以存档。 */
inline constexpr std::string_view ERROR_NO_MACHINE = "states.noMachine";
/** 主机没有通电。 */
inline constexpr std::string_view ERROR_NOT_POWERED = "states.notPowered";
/** 当前主机型号或卡带不支持即时存档。 */
inline constexpr std::string_view ERROR_UNSUPPORTED = "states.unsupported";
/** 存档与现在的主机、卡带对不上（或数据不完整），主机已断电。 */
inline constexpr std::string_view ERROR_INCOMPATIBLE = "states.incompatible";
/** 这个槽里没有存档。 */
inline constexpr std::string_view ERROR_SLOT_EMPTY = "states.slotEmpty";
/** 文件不是即时存档文件（格式不对、损坏）。 */
inline constexpr std::string_view ERROR_INVALID_FILE = "states.invalidFile";
/** 存档属于另一个机型或卡带。 */
inline constexpr std::string_view ERROR_MISMATCH = "states.mismatch";
/** 无法读写文件。 */
inline constexpr std::string_view ERROR_FILE_FAILED = "states.fileFailed";
/** 文件名不合格。 */
inline constexpr std::string_view ERROR_INVALID_FILE_NAME = "states.invalidFileName";
/** 调试输出目录里没有这个文件。 */
inline constexpr std::string_view ERROR_FILE_NOT_FOUND = "states.fileNotFound";

}  // namespace ember::contracts::states
