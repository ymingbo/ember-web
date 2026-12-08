/*
 * ------------------------------------------------------------------------
 * 名称：audio-capture-open.hpp
 * 说明：按设备标识打开声音采集：普通输入设备走 miniaudio，“系统播放声音（不含本程序）”走按进程回环。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：设备标识见 audio-device-list.hpp；miniaudio 的头文件不外露。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "platform/audio/audio-capture.hpp"

namespace ember::platform {

/** “系统播放声音（不含本程序）”的设备标识。 */
inline constexpr const char* PROCESS_LOOPBACK_DEVICE_ID = "loopback:other-processes";

/**
 * 打开声音输入设备并开始采集。
 * @param deviceId 设备标识。
 * @param sampleRate 采样率（赫兹）。
 * @param failure 失败时写入原因。
 * @return 成功返回采集对象，失败返回空指针。
 */
[[nodiscard]] std::unique_ptr<AudioCapture> openAudioCapture(const std::string& deviceId, unsigned sampleRate, std::string& failure);

}  // namespace ember::platform
