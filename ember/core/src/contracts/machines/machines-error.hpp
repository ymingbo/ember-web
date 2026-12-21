/*
 * ------------------------------------------------------------------------
 * 名称：machines-error.hpp
 * 说明：machines 模块的错误码：机型不存在、不需要或尚未支持 ROM、ROM 文件读取与校验失败、没有添加 ROM，经 shared::CoreError 抛出，说明面向用户。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：错误码以模块名 machines 开头。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string_view>

namespace ember::contracts::machines {

/** 没有这个机型。 */
inline constexpr std::string_view ERROR_NOT_FOUND = "machines.notFound";
/** 这个机型不需要 ROM（fc）。 */
inline constexpr std::string_view ERROR_ROM_NOT_NEEDED = "machines.romNotNeeded";
/** 这个机型程序里还没有实现。 */
inline constexpr std::string_view ERROR_UNSUPPORTED = "machines.unsupported";
/** ROM 源文件不存在。 */
inline constexpr std::string_view ERROR_FILE_NOT_FOUND = "machines.fileNotFound";
/** ROM 源文件无法读取：不是普通文件、没有权限或读取中途失败。 */
inline constexpr std::string_view ERROR_FILE_UNREADABLE = "machines.fileUnreadable";
/** ROM 文件的格式或大小不符合这个机型。 */
inline constexpr std::string_view ERROR_ROM_INVALID = "machines.romInvalid";
/** 无法读写 ROM 目录里的文件与选择记录。 */
inline constexpr std::string_view ERROR_ROM_ACCESS_FAILED = "machines.romAccessFailed";
/** 这个机型的 ROM 目录里没有这个文件。 */
inline constexpr std::string_view ERROR_ROM_FILE_NOT_FOUND = "machines.romFileNotFound";
/** 这个机型开机必须有卡带（fc），改用 cartridges.load。 */
inline constexpr std::string_view ERROR_CARTRIDGE_REQUIRED = "machines.cartridgeRequired";
/** 这个机型还没有添加 ROM。 */
inline constexpr std::string_view ERROR_NO_ROM = "machines.noRom";
/** 这个机型没有这个扩展槽。 */
inline constexpr std::string_view ERROR_NO_SUCH_SLOT = "machines.noSuchSlot";
/** 这张卡插不进这个槽（不认识、机型没有或槽不接受）。 */
inline constexpr std::string_view ERROR_CARD_NOT_ALLOWED = "machines.cardNotAllowed";
/** 这个机型的卡目录里没有这个 ROM 卡文件。 */
inline constexpr std::string_view ERROR_CARD_FILE_MISSING = "machines.cardFileMissing";
/** ROM 卡文件不合格：不是 .rom、为空或超过上限。 */
inline constexpr std::string_view ERROR_CARD_FILE_INVALID = "machines.cardFileInvalid";
/** 这个机型没有这个端口。 */
inline constexpr std::string_view ERROR_NO_SUCH_PORT = "machines.noSuchPort";
/** 这个设备接不进这个端口（不在端口的 choices 里，或端口被另一个端口的设备占用）。 */
inline constexpr std::string_view ERROR_PORT_DEVICE_NOT_ALLOWED = "machines.portDeviceNotAllowed";

}  // namespace ember::contracts::machines
