/*
 * ------------------------------------------------------------------------
 * 名称：disk2.hpp
 * 说明：设备类型 disk2：5.25 英寸软驱控制器（苹果 Disk II 式的 16 个软开关），接主机的软驱 A。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：寄存器 r0 到 r15（读写都有副作用；奇数号读出 0，
 *       peek 读出 0）；状态 motor、track、inserted、writeMode；
 *       选项 format：apple（默认，认 .dsk、.do、.po、.nib、.woz）或 pyramid（金字塔学习机的盘）；
 *       一个位 4 微秒，马达关指令之后约一秒才停转；控制器见 logic/hardware/disk2/disk2.hpp。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 disk2 的声明：选项 format 与路由里的寄存器名；合格返回空字符串。 */
std::string checkDisk2(const contracts::hardware::HardwareDevice& spec);

/**
 * 创建 disk2，environment 要提供调度器、主时钟与软驱。
 *
 * @throws shared::CoreError hardware.floppyUnavailable：主机没有软驱。
 */
std::unique_ptr<contracts::hardware::CartridgeDevice> createDisk2(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
