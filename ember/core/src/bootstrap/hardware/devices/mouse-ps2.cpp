/*
 * ------------------------------------------------------------------------
 * 名称：mouse-ps2.cpp
 * 说明：设备类型 mouse-ps2 的实现，见 mouse-ps2.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：鼠标按 CPU 周期计时，周期数由调度器的主时钟换算。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/mouse-ps2.hpp"

#include <optional>
#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "bootstrap/hardware/input-port.hpp"
#include "bootstrap/hardware/mouse-motion.hpp"
#include "logic/hardware/mouse-ps2/mouse-ps2.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "mouse-ps2";

/** 位 0：时钟线或数据线的电平。 */
constexpr std::uint8_t LINE_BIT = 0x01;

/** 把一步里的按键换成鼠标模块的按键位。 */
std::uint8_t mouseButtons(const MouseStep& step) {
  return static_cast<std::uint8_t>((step.left ? logic::hardware::MousePs2::BUTTON_LEFT : 0) |
                                   (step.right ? logic::hardware::MousePs2::BUTTON_RIGHT : 0) |
                                   (step.middle ? logic::hardware::MousePs2::BUTTON_MIDDLE : 0));
}

/** PS/2 鼠标设备。 */
class MousePs2Device final : public hw::PortDevice {
 public:
  MousePs2Device(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment)
      : scheduler_(environment.scheduler),
        cpuClock_(environment.cpuClock),
        mouse_(option<bool>(spec, "xFirst", false)),
        speed_(static_cast<double>(option<std::int64_t>(spec, "speedPercent", 100)) / 100.0) {}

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

  [[nodiscard]] std::uint32_t state(std::string_view name) const override { unknownRegister(TYPE, name); }

  void write(std::uint16_t address, std::uint8_t value) override {
    if (address == PORT_4016_ADDRESS) mouse_.write(value, cycles());
  }

  hw::BusRead read(std::uint16_t address) override {
    if (address != PORT_4017_ADDRESS) return hw::releaseBus();
    return mouse_.read(cycles()) ? hw::driveBus(LINE_BIT, LINE_BIT) : hw::releaseBus();
  }

  bool mouse(const hw::MouseInput& input) override {
    noteConnection(input, connected_);
    hw::MouseInput scaled = input;
    scaled.dx *= speed_;
    scaled.dy *= speed_;
    const std::optional<MouseStep> step = motion_.take(scaled);
    if (!step) return false;
    mouse_.move(step->dx, step->dy, mouseButtons(*step), cycles());
    return true;
  }

  /** 鼠标插在手柄 2 的插座上：界面捕获鼠标期间接通并占用插座，没有捕获时不驱动任何位。 */
  [[nodiscard]] std::optional<hw::PadSocket> padSocket() const override {
    return hw::PadSocket{1U, hw::PadOccupant::Mouse, connected_};
  }

  void saveState(hw::StateWriter& out) const override {
    out.section(hw::stateTag("DMP2"));
    mouse_.saveState(out);
  }

  /* 位移的小数余量不存，读档后从零重新累积；接通状态由界面的捕获决定，保持现状。 */
  void loadState(hw::StateReader& in) override {
    in.section(hw::stateTag("DMP2"));
    mouse_.loadState(in);
    motion_.reset();
  }

 private:
  /** 现在的 CPU 周期数。 */
  [[nodiscard]] std::uint64_t cycles() const { return static_cast<std::uint64_t>(cpuClock_.toCycles(scheduler_.now())); }

  hw::Scheduler& scheduler_;
  hw::ClockDomain cpuClock_;
  logic::hardware::MousePs2 mouse_;
  /** 界面位移换成鼠标计数时的倍数：有的卡对计数只走一部分，靠它补上。 */
  double speed_;
  /** 界面的鼠标事件到整数位移的换算。 */
  MouseMotion motion_;
  /** 界面是否正捕获着鼠标。 */
  bool connected_{false};
};

}  /* namespace */

/** 核对选项名与类型，speedPercent 只能是 10 到 1000。 */
std::string checkMousePs2(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {"xFirst", "speedPercent"}); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<bool>(spec, "xFirst", "布尔值"); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<std::int64_t>(spec, "speedPercent", "整数"); !problem.empty()) return problem;
  const std::int64_t speed = option<std::int64_t>(spec, "speedPercent", 100);
  if (speed < 10 || speed > 1000) return "选项 speedPercent 只能是 10 到 1000";
  return {};
}

/** 创建 PS/2 鼠标设备。 */
std::unique_ptr<hw::PortDevice> createMousePs2(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment) {
  return std::make_unique<MousePs2Device>(spec, environment);
}

}  /* namespace ember::bootstrap::hardware */
