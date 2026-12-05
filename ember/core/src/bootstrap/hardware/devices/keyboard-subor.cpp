/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-subor.cpp
 * 说明：设备类型 keyboard-subor 的实现，见 keyboard-subor.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/keyboard-subor.hpp"

#include <optional>
#include <string_view>

#include "bootstrap/hardware/devices/scanned-keyboard.hpp"
#include "logic/hardware/keyboard-subor/keyboard-subor.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

using Keyboard = logic::hardware::KeyboardSubor;

/** 小霸王式键盘的设备类型名；没有状态。 */
struct SuborKeyboardTraits {
  static constexpr std::string_view TYPE = "keyboard-subor";

  static std::uint32_t state(const Keyboard& keyboard, std::string_view name) {
    static_cast<void>(keyboard);
    unknownRegister(TYPE, name);
  }
};

/** 选项 keys 的文字换成键位表；不认识的返回空。 */
std::optional<Keyboard::KeyTable> keyTableOf(const hw::HardwareDevice& spec) {
  const std::string keys = option<std::string>(spec, "keys", "subor");
  if (keys == "subor") return Keyboard::KeyTable::Subor;
  if (keys == "bbg") return Keyboard::KeyTable::Bbg;
  return std::nullopt;
}

/** 选项 layout 的文字换成接线；不认识的返回空。 */
std::optional<Keyboard::Layout> layoutOf(const hw::HardwareDevice& spec) {
  const std::string layout = option<std::string>(spec, "layout", "full");
  if (layout == "full") return Keyboard::Layout::Full;
  if (layout == "reduced") return Keyboard::Layout::Reduced;
  if (layout == "extended") return Keyboard::Layout::Extended;
  if (layout == "bt686") return Keyboard::Layout::FullAltAtPause;
  return std::nullopt;
}

/** 按声明配好的键盘；选项要先经检查。 */
Keyboard configured(const hw::HardwareDevice& spec) {
  Keyboard keyboard(keyTableOf(spec).value_or(Keyboard::KeyTable::Subor));
  keyboard.setLayout(layoutOf(spec).value_or(Keyboard::Layout::Full), option<bool>(spec, "altAtEnd", false));
  return keyboard;
}

}  /* namespace */

/** 核对选项名、类型与取值，再按所选键位表核对键位表。 */
std::string checkKeyboardSubor(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {"keys", "layout", "altAtEnd"}); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<std::string>(spec, "keys", "文字"); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<std::string>(spec, "layout", "文字"); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<bool>(spec, "altAtEnd", "布尔值"); !problem.empty()) return problem;
  const std::optional<Keyboard::KeyTable> keys = keyTableOf(spec);
  if (!keys) return "选项 keys 只能是 subor、bbg";
  const std::optional<Keyboard::Layout> layout = layoutOf(spec);
  if (!layout) return "选项 layout 只能是 full、reduced、extended、bt686";
  if (*keys == Keyboard::KeyTable::Bbg && *layout != Keyboard::Layout::Full) return "键位表 bbg 只能用 layout full";
  return checkKeymap(spec, configured(spec));
}

/** 创建小霸王式键盘设备，按选项配好键位表与接线。 */
std::unique_ptr<hw::PortDevice> createKeyboardSubor(const hw::HardwareDevice& spec,
                                                    const hw::DeviceEnvironment& environment) {
  static_cast<void>(environment);
  return std::make_unique<ScannedKeyboardDevice<Keyboard, SuborKeyboardTraits>>(spec, configured(spec));
}

}  /* namespace ember::bootstrap::hardware */
