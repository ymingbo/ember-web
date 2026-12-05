/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-xt.hpp
 * 说明：设备类型 keyboard-xt：直接接在输入口上的 XT 键盘，
 *       程序经 $4016 的命令分两次取走每帧报的扫描码。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：没有选项，不支持键位表；协议见 logic/hardware/keyboard-xt/keyboard-xt.hpp；
 *       每帧同步一次：设备没有帧信号，所以在第一次读写时同步，
 *       之后每过一帧的时间（按卡带制式的帧率）
 *       在下一次读写时再同步；读到的位按线或叠加在手柄口之上；没有寄存器与状态。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 keyboard-xt 的声明：没有选项；合格返回空字符串。 */
std::string checkKeyboardXt(const contracts::hardware::HardwareDevice& spec);

/** 创建 keyboard-xt，environment 要提供调度器与主时钟频率。 */
std::unique_ptr<contracts::hardware::PortDevice> createKeyboardXt(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
