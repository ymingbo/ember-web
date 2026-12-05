/*
 * ------------------------------------------------------------------------
 * 名称：mouse-subor24.hpp
 * 说明：设备类型 mouse-subor24：小霸王学习卡的 24 位串口鼠标，接在输入口上。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：选项 invertCounts（布尔，默认 false）：包里两个位移的大小取反送出；
 *       port（整数 1 或 2，默认 1）：包从 $4016 还是 $4017 的位 0 读出；
 *       没有读包时位 0 不被鼠标驱动，手柄口的按键照常读到；状态 shifting（包是否还有没读走的位）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 mouse-subor24 的声明：选项名与类型、port 只能是 1 或 2；合格返回空字符串。 */
std::string checkMouseSubor24(const contracts::hardware::HardwareDevice& spec);

/** 创建 mouse-subor24；鼠标不需要主机资源，environment 不用。 */
std::unique_ptr<contracts::hardware::PortDevice> createMouseSubor24(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
