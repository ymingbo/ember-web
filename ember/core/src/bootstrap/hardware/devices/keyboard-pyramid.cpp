/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-pyramid.cpp
 * 说明：设备类型 keyboard-pyramid 的实现，见 keyboard-pyramid.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/keyboard-pyramid.hpp"

#include <optional>
#include <string_view>

#include "bootstrap/hardware/devices/scanned-keyboard.hpp"
#include "logic/hardware/keyboard-pyramid/keyboard-pyramid.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

using Keyboard = logic::hardware::KeyboardPyramid;

/** 逐列读出的矩阵键盘的设备类型名；没有状态。 */
struct PyramidKeyboardTraits {
  static constexpr std::string_view TYPE = "keyboard-pyramid";

  static std::uint32_t state(const Keyboard& keyboard, std::string_view name) {
    static_cast<void>(keyboard);
    unknownRegister(TYPE, name);
  }
};

/** 选项 protocol 的文字换成扫描写法；不认识的返回空。 */
std::optional<Keyboard::Protocol> protocolOf(const hw::HardwareDevice& spec) {
  const std::string protocol = option<std::string>(spec, "protocol", "pyramid");
  if (protocol == "pyramid") return Keyboard::Protocol::Pyramid;
  if (protocol == "zecheng") return Keyboard::Protocol::Zecheng;
  if (protocol == "kingwon") return Keyboard::Protocol::Kingwon;
  return std::nullopt;
}

}  /* namespace */

/** 核对选项名与取值，再按所选写法的键位表核对键位表。 */
std::string checkKeyboardPyramid(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {"protocol"}); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<std::string>(spec, "protocol", "文字"); !problem.empty()) return problem;
  const std::optional<Keyboard::Protocol> protocol = protocolOf(spec);
  if (!protocol) return "选项 protocol 只能是 pyramid、zecheng、kingwon";
  return checkKeymap(spec, Keyboard(*protocol));
}

/** 创建逐列读出的矩阵键盘设备。 */
std::unique_ptr<hw::PortDevice> createKeyboardPyramid(const hw::HardwareDevice& spec,
                                                      const hw::DeviceEnvironment& environment) {
  static_cast<void>(environment);
  return std::make_unique<ScannedKeyboardDevice<Keyboard, PyramidKeyboardTraits>>(
      spec, Keyboard(protocolOf(spec).value_or(Keyboard::Protocol::Pyramid)));
}

}  /* namespace ember::bootstrap::hardware */
