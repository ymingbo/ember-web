/*
 * ------------------------------------------------------------------------
 * 名称：cheats.hpp
 * 说明：金手指模块的登记函数声明。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#pragma once

#include "bootstrap/module-registry.hpp"

namespace ember::bootstrap {

/**
 * 登记金手指模块：登记“金手指”分组的设置项，创建服务（取用运行服务、检查器服务、首选项）
 * 并登记 cheats.* 请求；须排在 preferences、runtime 与 inspector 之后。
 */
void registerCheats(ModuleRegistry& registry);

}  // namespace ember::bootstrap
