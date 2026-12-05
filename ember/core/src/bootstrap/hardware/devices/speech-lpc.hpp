/*
 * ------------------------------------------------------------------------
 * 名称：speech-lpc.hpp
 * 说明：设备类型 speech-lpc：学习机的语音芯片，声音混进机器的声音。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：选项 variant：subor、bbg、yuxing（默认）、bung、lingtong；
 *       读寄存器 status（芯片状态）、ready（位 6 为 1 表示还能收数据）；
 *       写寄存器 data（一个码流字节）、nibble（半个字节，低半在先）、
 *       pe（$5x 送一个半字节，其他值复位芯片）、yuxing（$00 复位、
 *       $FF 开始接收、$Cx 送一个半字节）、reset；状态 ended、pending、playing。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 speech-lpc 的声明：选项名、variant 的取值与路由里的寄存器名；合格返回空字符串。 */
std::string checkSpeechLpc(const contracts::hardware::HardwareDevice& spec);

/** 创建 speech-lpc，environment 要提供调度器与主时钟频率。 */
std::unique_ptr<contracts::hardware::CartridgeDevice> createSpeechLpc(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
