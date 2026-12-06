/*
 * ------------------------------------------------------------------------
 * 名称：mouse-ps2.hpp
 * 说明：设备类型 mouse-ps2：直接接在输入口线上的 PS/2 鼠标，写 $4016、读 $4017 位 0。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：选项 xFirst（布尔，默认 false）：包里先放横向位移再放纵向位移；
 *       选项 speedPercent（整数 10 到 1000，默认 100）：界面位移换成鼠标计数时的百分比；
 *       接线与协议见 logic/hardware/mouse-ps2/mouse-ps2.hpp；
 *       线为低时位 0 驱动为 1，其余时候不驱动。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 mouse-ps2 的声明：选项名与类型；合格返回空字符串。 */
std::string checkMousePs2(const contracts::hardware::HardwareDevice& spec);

/** 创建 mouse-ps2，environment 要提供调度器与 CPU 的时钟域。 */
std::unique_ptr<contracts::hardware::PortDevice> createMousePs2(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
