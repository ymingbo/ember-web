/*
 * ------------------------------------------------------------------------
 * 名称：printer-parallel.hpp
 * 说明：设备类型 printer-parallel：接在主机并口上的打印机的寄存器：
 *       卡带的寄存器路由或脚本经它送数据与控制线、读状态线。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：打印机本身属于主机（虚拟针式打印机，
 *       把页保存成图片），本设备只是并口的寄存器入口，没有选项；
 *       写寄存器：data（数据线）、strobeN、selectN、lineFeedN、
 *       reset（取写入值的位 0 作为那根线的电平，1 为高）；
 *       读寄存器：status（位 0 busyN、位 1 ack、位 2 paperOut、
 *       位 3 select、位 4 error，都是引脚电平）；
 *       状态 busyN、ack、paperOut、select、error 是同一批引脚的电平，值为 0 或 1。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 printer-parallel 的声明：没有选项，路由里的寄存器名要认识；合格返回空字符串。 */
std::string checkPrinterParallel(const contracts::hardware::HardwareDevice& spec);

/** 创建 printer-parallel，environment 要提供主机的并口。 */
std::unique_ptr<contracts::hardware::CartridgeDevice> createPrinterParallel(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
