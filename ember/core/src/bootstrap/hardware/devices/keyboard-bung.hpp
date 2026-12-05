/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-bung.hpp
 * 说明：设备类型 keyboard-bung：邦谷的 AT 键盘接口，
 *       卡带地址范围内的设备，由卡带的寄存器路由或脚本读写。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：寄存器：写 control（两根线与软件标志），
 *       读 status（读出时清中断请求）、clear（读出 0，清中断请求）；
 *       事件：irq（键盘请求中断）、irqRelease（请求清除）；没有选项，键位表由键盘模块自带；
 *       每帧检测一次按键，按住的键会重复；协议见 logic/hardware/keyboard-bung/keyboard-bung.hpp。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 keyboard-bung 的声明：没有选项，核对路由里读写的寄存器名；合格返回空字符串。 */
std::string checkKeyboardBung(const contracts::hardware::HardwareDevice& spec);

/** 创建 keyboard-bung，environment 要提供调度器、主时钟、帧率与 CPU 的时钟域。 */
std::unique_ptr<contracts::hardware::CartridgeDevice> createKeyboardBung(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
