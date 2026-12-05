/*
 * ------------------------------------------------------------------------
 * 名称：declaration.cpp
 * 说明：设备目录里各设备共用的小部件的实现，见 declaration.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/declaration.hpp"

#include <stdexcept>
#include <variant>

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

/** 逐项核对选项名，遇到不在 allowed 里的第一项就返回说明。 */
std::string checkOptionNames(const hw::HardwareDevice& spec,
                             std::initializer_list<std::string_view> allowed) {
  for (const auto& [name, value] : spec.options) {
    bool known = false;
    for (const std::string_view item : allowed) known = known || item == name;
    if (!known) return "不认识的选项：" + name;
  }
  return {};
}

namespace {

/** name 在不在 names 里。 */
bool listed(std::initializer_list<std::string_view> names, std::string_view name) {
  for (const std::string_view item : names) {
    if (item == name) return true;
  }
  return false;
}

/** 把寄存器名用顿号连起来，写进说明。 */
std::string joined(std::initializer_list<std::string_view> names) {
  std::string text;
  for (const std::string_view item : names) {
    if (!text.empty()) text += "、";
    text += item;
  }
  return text;
}

}  /* namespace */

/** 逐条路由核对读写的寄存器名，遇到第一个不认识的就返回说明。 */
std::string checkRouteRegisters(const hw::HardwareDevice& spec, std::initializer_list<std::string_view> reads,
                                std::initializer_list<std::string_view> writes) {
  for (const hw::RegisterRoute& route : spec.routes) {
    if (!route.read.empty() && !listed(reads, route.read)) return "读寄存器只能是 " + joined(reads) + "：" + route.read;
    if (!route.write.empty() && !listed(writes, route.write)) return "写寄存器只能是 " + joined(writes) + "：" + route.write;
  }
  return {};
}

/** 表里有就换成设备的键位名，没有就照原名。 */
std::string_view KeyMap::resolve(std::string_view code) const {
  const auto found = entries_.find(std::string(code));
  return found == entries_.end() ? code : std::string_view(found->second);
}

/** 抛出带设备名与寄存器名的越界错误，设备目录之外的调用方按 out_of_range 处理。 */
void unknownRegister(std::string_view device, std::string_view name) {
  throw std::out_of_range(std::string(device) + " 没有这个寄存器：" + std::string(name));
}

}  /* namespace ember::bootstrap::hardware */
