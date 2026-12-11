/*
 * ------------------------------------------------------------------------
 * 名称：mouse-bung.cpp
 * 说明：设备类型 mouse-bung 的实现，见 mouse-bung.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/mouse-bung.hpp"

#include <array>
#include <optional>
#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "bootstrap/hardware/mouse-motion.hpp"
#include "logic/hardware/mouse-bung/mouse-bung.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "mouse-bung";

using logic::hardware::MouseBung;

/** 邦谷鼠标设备。 */
class MouseBungDevice final : public hw::CartridgeDevice {
 public:
  void reset(bool power) override {
    static_cast<void>(power);
    mouse_.reset();
    motion_.reset();
    report_ = MouseBung::encode(MouseBung::Report{});
  }

  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    static_cast<void>(sideEffects);
    if (name == "report0") return report_[0];
    if (name == "report1") return report_[1];
    if (name == "report2") return report_[2];
    unknownRegister(TYPE, name);
  }

  void writeRegister(std::string_view name, std::uint8_t value) override {
    static_cast<void>(value);
    if (name != "take") unknownRegister(TYPE, name);
    report_ = MouseBung::encode(mouse_.take());
  }

  [[nodiscard]] std::uint32_t state(std::string_view name) const override { unknownRegister(TYPE, name); }

  bool mouse(const hw::MouseInput& input) override {
    const std::optional<MouseStep> step = motion_.take(input);
    if (!step) return false;
    const auto buttons = static_cast<std::uint8_t>((step->left ? MouseBung::BUTTON_LEFT : 0) | (step->right ? MouseBung::BUTTON_RIGHT : 0) |
                                                   (step->middle ? MouseBung::BUTTON_MIDDLE : 0));
    mouse_.move(step->dx, step->dy, buttons);
    return true;
  }

  void saveState(hw::StateWriter& out) const override {
    out.section(hw::stateTag("DMBG"));
    mouse_.saveState(out);
    out.bytes(report_);
  }

  /* 位移的小数余量不存，读档后从零重新累积。 */
  void loadState(hw::StateReader& in) override {
    in.section(hw::stateTag("DMBG"));
    mouse_.loadState(in);
    in.bytes(report_);
    motion_.reset();
  }

 private:
  MouseBung mouse_;
  /** 界面的鼠标事件到整数位移的换算。 */
  MouseMotion motion_;
  /** 最近一次取走的报告。 */
  std::array<std::uint8_t, MouseBung::REPORT_BYTES> report_{MouseBung::encode(MouseBung::Report{})};
};

}  /* namespace */

/** 没有选项，只核对路由里读写的寄存器名。 */
std::string checkMouseBung(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {}); !problem.empty()) return problem;
  return checkRouteRegisters(spec, {"report0", "report1", "report2"}, {"take"});
}

/** 创建邦谷鼠标设备。 */
std::unique_ptr<hw::CartridgeDevice> createMouseBung(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment) {
  static_cast<void>(spec);
  static_cast<void>(environment);
  return std::make_unique<MouseBungDevice>();
}

}  /* namespace ember::bootstrap::hardware */
