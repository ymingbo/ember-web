/*
 * ------------------------------------------------------------------------
 * 名称：devices.hpp
 * 说明：设备接入模块的登记函数声明。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#pragma once

#include "bootstrap/module-registry.hpp"

namespace ember::bootstrap {

/** 登记设备接入模块：创建设备接入服务、把保存的接入设置交给磁带机，并登记 devices.* 请求；须排在 runtime 与 media 之后。 */
void registerDevices(ModuleRegistry& registry);

}  // namespace ember::bootstrap
