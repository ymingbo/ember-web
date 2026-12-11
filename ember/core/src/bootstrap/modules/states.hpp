/*
 * ------------------------------------------------------------------------
 * 名称：states.hpp
 * 说明：即时存档模块的登记函数声明。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#pragma once

#include "bootstrap/module-registry.hpp"

namespace ember::bootstrap {

/**
 * 登记即时存档模块：创建服务（取用运行服务与调试文件写入）
 * 并登记 states.* 请求；须排在 runtime 与 output 之后。
 */
void registerStates(ModuleRegistry& registry);

}  // namespace ember::bootstrap
