/*
 * ------------------------------------------------------------------------
 * 名称：mouse-yuxing.hpp
 * 说明：设备类型 mouse-yuxing：裕兴学习卡的串行鼠标，接在输入口上。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-06
 * 备注：选项 port（整数 1 或 2，默认 1）：数据包从 $4016 还是 $4017 的位 0 读出；
 *       包的编码与移位见 logic/hardware/mouse-yuxing；
 *       鼠标插在手柄插座上，界面捕获鼠标期间占用插座；没有寄存器与状态。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 mouse-yuxing 的声明：选项名与类型、port 只能是 1 或 2；合格返回空字符串。 */
std::string checkMouseYuxing(const contracts::hardware::HardwareDevice& spec);

/** 创建 mouse-yuxing；位移按帧锁存，帧长由 environment 的主时钟与帧率换算。 */
std::unique_ptr<contracts::hardware::PortDevice> createMouseYuxing(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
