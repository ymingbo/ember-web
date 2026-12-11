/*
 * ------------------------------------------------------------------------
 * 名称：inspector-error.hpp
 * 说明：inspector 契约：错误码，取值与 schema/inspector.schema.json 登记的一致。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string_view>

namespace ember::contracts::inspector {

/** 还没有装入卡带。 */
inline constexpr std::string_view ERROR_NO_CARTRIDGE = "inspector.noCartridge";
/** 主机没有通电。 */
inline constexpr std::string_view ERROR_NOT_POWERED = "inspector.notPowered";
/** 当前主机型号不支持调试。 */
inline constexpr std::string_view ERROR_UNSUPPORTED = "inspector.unsupported";
/** 没有这个内存空间。 */
inline constexpr std::string_view ERROR_UNKNOWN_SPACE = "inspector.unknownSpace";
/** 访问范围超出内存空间的大小。 */
inline constexpr std::string_view ERROR_OUT_OF_RANGE = "inspector.outOfRange";
/** 目标是只读的。 */
inline constexpr std::string_view ERROR_READ_ONLY = "inspector.readOnly";
/** 状态模块、状态项不存在，或取值超出范围。 */
inline constexpr std::string_view ERROR_INVALID_STATE = "inspector.invalidState";
/** 断点的地址范围不合格。 */
inline constexpr std::string_view ERROR_INVALID_BREAKPOINT = "inspector.invalidBreakpoint";
/** 断点数量超过上限。 */
inline constexpr std::string_view ERROR_BREAKPOINT_LIMIT = "inspector.breakpointLimit";
/** 没有这个编号的断点。 */
inline constexpr std::string_view ERROR_NO_BREAKPOINT = "inspector.noBreakpoint";
/** 代码与数据标记已经在记录。 */
inline constexpr std::string_view ERROR_CDL_ACTIVE = "inspector.cdlActive";
/** 没有记录过代码与数据标记。 */
inline constexpr std::string_view ERROR_NO_CDL = "inspector.noCdl";
/** 文件名不合格。 */
inline constexpr std::string_view ERROR_INVALID_FILE_NAME = "inspector.invalidFileName";
/** 无法创建目录或写入文件。 */
inline constexpr std::string_view ERROR_FILE_FAILED = "inspector.fileFailed";
/** 同时进行的记录超过上限。 */
inline constexpr std::string_view ERROR_RECORDING_LIMIT = "inspector.recordingLimit";
/** 没有这个编号的记录（或它不是这种记录）。 */
inline constexpr std::string_view ERROR_NO_RECORDING = "inspector.noRecording";
/** 断点的条件表达式不合格。 */
inline constexpr std::string_view ERROR_INVALID_CONDITION = "inspector.invalidCondition";
/** 还没有开始过子程序统计。 */
inline constexpr std::string_view ERROR_NO_PROFILE = "inspector.noProfile";
/** 还没有开始过事件记录。 */
inline constexpr std::string_view ERROR_NO_EVENT_LOG = "inspector.noEventLog";
/** 监视项数量超过上限。 */
inline constexpr std::string_view ERROR_WATCH_LIMIT = "inspector.watchLimit";
/** 没有监视这个路径。 */
inline constexpr std::string_view ERROR_NO_WATCH = "inspector.noWatch";
/** 搜索的参数不合格（范围、数值宽度、比较方式或值）。 */
inline constexpr std::string_view ERROR_INVALID_SEARCH = "inspector.invalidSearch";
/** 没有这个编号的搜索。 */
inline constexpr std::string_view ERROR_NO_SEARCH = "inspector.noSearch";
/** 同时进行的搜索或搜索的范围超过上限。 */
inline constexpr std::string_view ERROR_SEARCH_LIMIT = "inspector.searchLimit";
/** 还没有开始过访问记录。 */
inline constexpr std::string_view ERROR_NO_ACCESS_LOG = "inspector.noAccessLog";
/** 调试输出目录里没有这个文件。 */
inline constexpr std::string_view ERROR_FILE_NOT_FOUND = "inspector.fileNotFound";
/** 没有在录声音。 */
inline constexpr std::string_view ERROR_NO_AUDIO_RECORDING = "inspector.noAudioRecording";
/** PPU 视图的种类不认识。 */
inline constexpr std::string_view ERROR_INVALID_VIEW = "inspector.invalidView";
/** 符号数量超过上限。 */
inline constexpr std::string_view ERROR_SYMBOL_LIMIT = "inspector.symbolLimit";
/** 没有可用的录像（没录过、没读过，或没有在录制与回放）。 */
inline constexpr std::string_view ERROR_NO_MOVIE = "inspector.noMovie";
/** 录像文件的内容不合格。 */
inline constexpr std::string_view ERROR_INVALID_MOVIE = "inspector.invalidMovie";
/** 补丁文件不是 IPS 或 BPS、内容不完整，或与当前卡带不匹配。 */
inline constexpr std::string_view ERROR_INVALID_PATCH = "inspector.invalidPatch";
/** 卡带里没有来自 NES 文件的 ROM 存储区，没有可以存成 NES 文件或生成补丁的内容。 */
inline constexpr std::string_view ERROR_NO_ROM_FILE = "inspector.noRomFile";
/** 图片尺寸与图块格式不符，或图块参数不合格。 */
inline constexpr std::string_view ERROR_INVALID_TILES = "inspector.invalidTiles";
/** 代码与数据标记与 PRG 不符，或反汇编的参数不合格。 */
inline constexpr std::string_view ERROR_INVALID_CDL = "inspector.invalidCdl";

}  // namespace ember::contracts::inspector
