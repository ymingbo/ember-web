/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-fc.hpp
 * 说明：设备类型 keyboard-fc：Family BASIC 键盘，写 $4016 选行与列，读 $4017 位 1-4 得到 4 个键。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：寄存器 scan（写）、data（读）；状态 row。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 keyboard-fc 的声明（没有选项，键位表的目标键位要在键盘上）；合格返回空字符串。 */
std::string checkKeyboardFc(const contracts::hardware::HardwareDevice& spec);

/** 创建 keyboard-fc；键盘不需要主机资源，environment 不用。 */
std::unique_ptr<contracts::hardware::PortDevice> createKeyboardFc(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
