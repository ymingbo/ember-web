/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-fc.cpp
 * 说明：设备类型 keyboard-fc 的实现，见 keyboard-fc.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/keyboard-fc.hpp"

#include <string_view>

#include "bootstrap/hardware/devices/scanned-keyboard.hpp"
#include "logic/hardware/keyboard-fc/keyboard-fc.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

/** Family BASIC 键盘的设备类型名与状态。 */
struct FamilyKeyboardTraits {
  static constexpr std::string_view TYPE = "keyboard-fc";

  /** 当前选中的行。 */
  static std::uint32_t state(const logic::hardware::KeyboardFc& keyboard, std::string_view name) {
    if (name == "row") return keyboard.row();
    unknownRegister(TYPE, name);
  }
};

}  /* namespace */

/** 键盘没有选项，只核对键位表。 */
std::string checkKeyboardFc(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {}); !problem.empty()) return problem;
  return checkKeymap<logic::hardware::KeyboardFc>(spec);
}

/** 创建 Family BASIC 键盘设备。 */
std::unique_ptr<hw::PortDevice> createKeyboardFc(const hw::HardwareDevice& spec,
                                                 const hw::DeviceEnvironment& environment) {
  static_cast<void>(environment);
  return std::make_unique<ScannedKeyboardDevice<logic::hardware::KeyboardFc, FamilyKeyboardTraits>>(spec);
}

}  /* namespace ember::bootstrap::hardware */
