/*
 * ------------------------------------------------------------------------
 * 名称：miniaudio-device-id.hpp
 * 说明：miniaudio 设备标识的内部辅助：把设备标识写成文字、按文字在设备表里找回设备；只给 platform/audio 目录里的实现文件使用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：文字形如“wasapi:{0.0.1.00000000}.{GUID}”：后端名加冒号加内容；
 *       Windows 的 WASAPI 标识是只含 ASCII 的宽字符串，直接转成文字；其他后端的标识按已用字节写成十六进制。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace ember::platform::audio_detail {

/** 把设备标识写成文字。 */
[[nodiscard]] std::string deviceIdText(ma_backend backend, const ma_device_id& id);

/**
 * 在 context 的设备表里找文字对应的设备。
 * @param type ma_device_type_capture 或 ma_device_type_playback。
 * @param found 找到时写入设备标识。
 */
[[nodiscard]] bool findDeviceId(ma_context& context, ma_device_type type, const std::string& text, ma_device_id& found);

}  // namespace ember::platform::audio_detail
