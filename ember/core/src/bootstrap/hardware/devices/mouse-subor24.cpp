/*
 * ------------------------------------------------------------------------
 * 名称：mouse-subor24.cpp
 * 说明：设备类型 mouse-subor24 的实现，见 mouse-subor24.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：包里是 1 的位把位 0 驱动为 1，是 0 的位不驱动；
 *       鼠标插在手柄插座上，界面捕获鼠标期间占用插座，
 *       这个口的手柄位读作 0。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/mouse-subor24.hpp"

#include <optional>
#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "bootstrap/hardware/input-port.hpp"
#include "bootstrap/hardware/mouse-motion.hpp"
#include "logic/hardware/mouse-subor24/mouse-subor24.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "mouse-subor24";

/** 位 0：包的数据位。 */
constexpr std::uint8_t DATA_BIT = 0x01;

/** 把一步里的按键换成鼠标模块的按键位；这种鼠标没有中键。 */
std::uint8_t mouseButtons(const MouseStep& step) {
  return static_cast<std::uint8_t>((step.left ? logic::hardware::MouseSubor24::BUTTON_LEFT : 0) |
                                   (step.right ? logic::hardware::MouseSubor24::BUTTON_RIGHT : 0));
}

/** 24 位串口鼠标设备。 */
class MouseSubor24Device final : public hw::PortDevice {
 public:
  explicit MouseSubor24Device(const hw::HardwareDevice& spec)
      : mouse_(option<bool>(spec, "invertCounts", false)),
        readAddress_(option<std::int64_t>(spec, "port", 1) == 2 ? PORT_4017_ADDRESS : PORT_4016_ADDRESS) {}

  void reset(bool power) override {
    static_cast<void>(power);
    mouse_.reset();
    motion_.reset();
  }

  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    static_cast<void>(sideEffects);
    unknownRegister(TYPE, name);
  }

  void writeRegister(std::string_view name, std::uint8_t value) override {
    static_cast<void>(value);
    unknownRegister(TYPE, name);
  }

  [[nodiscard]] std::uint32_t state(std::string_view name) const override {
    if (name == "shifting") return mouse_.shifting() ? 1U : 0U;
    unknownRegister(TYPE, name);
  }

  void write(std::uint16_t address, std::uint8_t value) override {
    if (address == PORT_4016_ADDRESS) mouse_.write(value);
  }

  hw::BusRead read(std::uint16_t address) override {
    if (address != readAddress_ || !mouse_.shifting()) return hw::releaseBus();
    return mouse_.read() ? hw::driveBus(DATA_BIT, DATA_BIT) : hw::releaseBus();
  }

  bool mouse(const hw::MouseInput& input) override {
    noteConnection(input, connected_);
    const std::optional<MouseStep> step = motion_.take(input);
    if (!step) return false;
    mouse_.move(step->dx, step->dy, mouseButtons(*step));
    return true;
  }

  /** 鼠标插在手柄插座上：界面捕获鼠标期间接通并占用插座，没有捕获时不驱动任何位。 */
  [[nodiscard]] std::optional<hw::PadSocket> padSocket() const override {
    return hw::PadSocket{readAddress_ == PORT_4017_ADDRESS ? 1U : 0U, hw::PadOccupant::Mouse, connected_};
  }

  void saveState(hw::StateWriter& out) const override {
    out.section(hw::stateTag("DMS4"));
    mouse_.saveState(out);
  }

  /* 位移的小数余量不存，读档后从零重新累积；接通状态由界面的捕获决定，保持现状。 */
  void loadState(hw::StateReader& in) override {
    in.section(hw::stateTag("DMS4"));
    mouse_.loadState(in);
    motion_.reset();
  }

 private:
  logic::hardware::MouseSubor24 mouse_;
  /** 包从哪个地址读出：$4016 或 $4017。 */
  std::uint16_t readAddress_;
  /** 界面的鼠标事件到整数位移的换算。 */
  MouseMotion motion_;
  /** 界面是否正捕获着鼠标。 */
  bool connected_{false};
};

}  /* namespace */

/** 先核对选项名与类型，再核对 port 的取值。 */
std::string checkMouseSubor24(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {"invertCounts", "port"}); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<bool>(spec, "invertCounts", "布尔值"); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<std::int64_t>(spec, "port", "整数"); !problem.empty()) return problem;
  const std::int64_t port = option<std::int64_t>(spec, "port", 1);
  if (port != 1 && port != 2) return "选项 port 只能是 1 或 2";
  return {};
}

/** 创建 24 位串口鼠标设备。 */
std::unique_ptr<hw::PortDevice> createMouseSubor24(const hw::HardwareDevice& spec,
                                                   const hw::DeviceEnvironment& environment) {
  static_cast<void>(environment);
  return std::make_unique<MouseSubor24Device>(spec);
}

}  /* namespace ember::bootstrap::hardware */
