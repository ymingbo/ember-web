/*
 * ------------------------------------------------------------------------
 * 名称：audio-device-list.hpp
 * 说明：系统声音设备的列表：列出声音输入设备与声音输出设备（集成声卡、USB 声卡等全部已启用的设备，再加上系统里已禁用或没有插入的设备）；Windows 的声音输入还列出“系统播放声音（不含 Ember 自己的声音）”（Windows 10 build 20348 起）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：每次调用都重新枚举，不缓存；设备标识由声音后端名加冒号加设备自己的标识组成（Windows 的 WASAPI 是端点标识的文字），同一个设备每次列出都相同；“系统播放声音”的标识是 audio-capture-open.hpp 里的 PROCESS_LOOPBACK_DEVICE_ID；
 *       没有任何真实设备时 miniaudio 会选用的静音后端视为没有设备；miniaudio 的头文件只在本目录的实现文件里包含，对外隐藏。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string>
#include <vector>

namespace ember::platform {

/** 设备的方向。 */
enum class AudioDeviceKind { Capture, Playback };

/** 系统里的一个声音设备。 */
struct AudioDeviceInfo {
  /** 设备标识。 */
  std::string id;
  /** 设备名称（UTF-8），取系统里显示的名字。 */
  std::string name;
  /** 是否是系统默认的设备。 */
  bool isDefault{false};
  /** 设备此刻能不能用：false 是系统里已禁用或没有插入的设备（只补在列表后面，不能打开）。 */
  bool available{true};
  /** 当前系统用不了这个设备的原因（如“需要 Windows 11”）；空表示没有。 */
  std::string unavailableReason;
};

/**
 * 列出此刻可用的声音设备。
 * @param kind 声音输入或声音输出。
 * @param failure 失败时写入原因。
 * @return 设备列表，按系统给出的顺序排列；失败或没有设备时为空。
 */
[[nodiscard]] std::vector<AudioDeviceInfo> listAudioDevices(AudioDeviceKind kind, std::string& failure);

}  // namespace ember::platform
