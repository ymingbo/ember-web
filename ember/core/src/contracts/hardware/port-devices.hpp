/*
 * ------------------------------------------------------------------------
 * 名称：port-devices.hpp
 * 说明：硬件契约：整机学习机的端口（手柄口 1、手柄口 2、并口、串口）与能接在端口上的设备的名字，
 *       以及机型开机时的端口配置。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：端口与设备的名字同时是 machines 模块请求里的字符串，见 docs/15-端口.md；
 *       同一种设备（鼠标、打印机、调制解调器）同一时刻只接在一个端口上。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace ember::contracts::hardware {

/** 手柄口 1（$4016 的手柄插座）。 */
inline constexpr std::string_view PORT_PAD1 = "pad1";
/** 手柄口 2（$4017 的手柄插座）。 */
inline constexpr std::string_view PORT_PAD2 = "pad2";
/** 并口。 */
inline constexpr std::string_view PORT_PARALLEL = "parallel";
/** 串口。 */
inline constexpr std::string_view PORT_SERIAL = "serial";

/** 标准手柄。 */
inline constexpr std::string_view DEVICE_JOYPAD = "joypad";
/** 鼠标。 */
inline constexpr std::string_view DEVICE_MOUSE = "mouse";
/** 打印机。 */
inline constexpr std::string_view DEVICE_PRINTER = "printer";
/** PC 通讯电缆（步步高并口上的 PC 服务端，把一个电脑目录共享成学习机的一个盘）。 */
inline constexpr std::string_view DEVICE_PCLINK = "pclink";
/** 调制解调器。 */
inline constexpr std::string_view DEVICE_MODEM = "modem";
/** 什么也不接。 */
inline constexpr std::string_view DEVICE_NONE = "none";

/** 一个端口接着的设备。 */
struct PortAssignment {
  /** 端口名，PORT_*。 */
  std::string port;
  /** 设备名，DEVICE_*。 */
  std::string device;
};

/** 机型开机时的端口配置：没有列出的端口用机型自己的默认接法。 */
using PortConfig = std::vector<PortAssignment>;

}  /* namespace ember::contracts::hardware */
