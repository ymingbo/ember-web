/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-subor.hpp
 * 说明：设备类型 keyboard-subor：小霸王式的半边矩阵键盘，13 个扫描位置，写 $4016 选位置与半边，
 *       读 $4017 位 1-4 得到 4 个键。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：选项 keys：subor（默认）、bbg，键位表；layout：full（默认）、reduced、extended、bt686，
 *       接线（bbg 键位表只能用 full）；altAtEnd（布尔，
 *       默认 false）：reduced 时 Alt 也接在 End 键的位置；
 *       各自的含义见 logic/hardware/keyboard-subor/keyboard-subor.hpp；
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

/** 检查 keyboard-subor 的声明：选项名与取值、键位表的目标键位要在键盘上；合格返回空字符串。 */
std::string checkKeyboardSubor(const contracts::hardware::HardwareDevice& spec);

/** 创建 keyboard-subor；键盘不需要主机资源，environment 不用。 */
std::unique_ptr<contracts::hardware::PortDevice> createKeyboardSubor(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
