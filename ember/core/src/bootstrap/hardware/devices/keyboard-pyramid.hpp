/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-pyramid.hpp
 * 说明：设备类型 keyboard-pyramid：逐列读出的矩阵键盘，
 *       写 $4016 选行与列，读 $4017 位 1 逐个读出键。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：选项 protocol：pyramid（默认）、zecheng、kingwon，三种扫描写法与各自的键位表见
 *       logic/hardware/keyboard-pyramid/keyboard-pyramid.hpp；
 *       寄存器 scan（写）、data（读）；没有状态。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 keyboard-pyramid 的声明：选项名、protocol 的取值与键位表；合格返回空字符串。 */
std::string checkKeyboardPyramid(const contracts::hardware::HardwareDevice& spec);

/** 创建 keyboard-pyramid；键盘不需要主机资源，environment 不用。 */
std::unique_ptr<contracts::hardware::PortDevice> createKeyboardPyramid(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
