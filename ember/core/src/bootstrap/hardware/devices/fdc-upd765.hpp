/*
 * ------------------------------------------------------------------------
 * 名称：fdc-upd765.hpp
 * 说明：设备类型 fdc-upd765：软驱控制器，接软驱 A，盘片经界面或调试服务随时插拔。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：寄存器 r0 到 r7 读写，就是控制器的寄存器号：0 状态 A、
 *       2 数字输出、3 磁带驱动、4 主状态、5 数据、7 数据率与盘片更换；
 *       状态 irq、dmaRequest、motor、inserted、cylinder；事件 irq（控制器请求中断，不直接接 CPU，
 *       需要中断的卡带由脚本的 onDevice 经 ctx.irq 自己拉低）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap::hardware {

/** 检查 fdc-upd765 的声明：没有选项，路由里的寄存器名只能是 r0 到 r7；合格返回空字符串。 */
std::string checkFdcUpd765(const contracts::hardware::HardwareDevice& spec);

/**
 * 创建 fdc-upd765，environment 要提供调度器、主时钟频率与软驱。
 *
 * @throws shared::CoreError 主机没有软驱（hardware.floppyUnavailable）。
 */
std::unique_ptr<contracts::hardware::CartridgeDevice> createFdcUpd765(
    const contracts::hardware::HardwareDevice& spec,
    const contracts::hardware::DeviceEnvironment& environment);

}  /* namespace ember::bootstrap::hardware */
