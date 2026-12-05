/*
 * ------------------------------------------------------------------------
 * 名称：mouse-bung.hpp
 * 说明：设备类型 mouse-bung：邦谷的鼠标，卡带地址范围内的设备；
 *       累积位移，由卡带脚本取走编好的 3 字节报告。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：寄存器：写 take（取走累积的位移与现在的按键，编成报告），
 *       读 report0、report1、report2（最近一次取走的报告）；
 *       报告的格式见 logic/hardware/mouse-bung/mouse-bung.hpp；没有选项与事件，不插在手柄插座上。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 mouse-bung 的声明：没有选项，核对路由里读写的寄存器名；合格返回空字符串。 */
std::string checkMouseBung(const contracts::hardware::HardwareDevice& spec);

/** 创建 mouse-bung。 */
std::unique_ptr<contracts::hardware::CartridgeDevice> createMouseBung(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
