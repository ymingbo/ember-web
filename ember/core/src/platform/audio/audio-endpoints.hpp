/*
 * ------------------------------------------------------------------------
 * 名称：audio-endpoints.hpp
 * 说明：系统里已禁用或没有插入的声音端点，以及按进程回环采集所需的系统信息：miniaudio 只列出已启用的设备，这里补上其余的，让用户能预先选好（设备启用或插上后自动接上）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：只有 Windows 的 WASAPI 有这个概念，其他系统返回空表；设备标识与 miniaudio 列出的 WASAPI 设备相同；不能在已经初始化成单线程套间的线程上改变套间，那种线程上按已有的套间使用。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <vector>

#include "platform/audio/audio-device-list.hpp"

namespace ember::platform {

/**
 * 列出已禁用或没有插入的声音端点（不含系统里已经不存在的）。
 * @param kind 声音输入或声音输出。
 * @return 设备列表，每项的 available 为 false；系统接口不可用时为空。
 */
[[nodiscard]] std::vector<AudioDeviceInfo> listInactiveAudioEndpoints(AudioDeviceKind kind);

/** 系统是否支持按进程回环采集（Windows 10 build 20348 起）。 */
[[nodiscard]] bool processLoopbackSupported();

/** 本进程的标识。 */
[[nodiscard]] unsigned long currentProcessId();

}  // namespace ember::platform
