/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-bung.cpp
 * 说明：设备类型 keyboard-bung 的实现，见 keyboard-bung.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：键盘的中断请求不接 CPU，只把事件交给监听者（卡带的脚本）；帧时钟按卡带声明的制式。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/keyboard-bung.hpp"

#include <functional>
#include <optional>
#include <string_view>
#include <utility>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/scheduler-state.hpp"
#include "logic/hardware/keyboard-bung/keyboard-bung.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "keyboard-bung";
/** 扫描码的个数。 */
constexpr unsigned SCAN_CODES = 256;

/** 邦谷 AT 键盘设备：每帧检测一次按键，中断请求变成事件。 */
class KeyboardBungDevice final : public hw::CartridgeDevice, private hw::EventListener {
 public:
  explicit KeyboardBungDevice(const hw::DeviceEnvironment& environment)
      : scheduler_(environment.scheduler),
        framePeriod_(static_cast<hw::MasterTime>(environment.masterClockHz / environment.framesPerSecond)),
        keyboard_(environment.scheduler, environment.cpuClock.ticksPerCycle) {
    keyboard_.requestChanged = [this](bool raise) {
      if (listener_) listener_(raise ? "irq" : "irqRelease");
    };
  }

  ~KeyboardBungDevice() override { stopFrameClock(); }

  KeyboardBungDevice(const KeyboardBungDevice&) = delete;
  KeyboardBungDevice& operator=(const KeyboardBungDevice&) = delete;

  void reset(bool power) override {
    keyboard_.reset(power);
    stopFrameClock();
    frameEvent_ = scheduler_.scheduleAt(scheduler_.now() + framePeriod_, *this, 0);
  }

  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    if (name == "status") return sideEffects ? keyboard_.readStatus() : keyboard_.status();
    if (name == "clear") {
      if (sideEffects) keyboard_.clearRequest();
      return 0;
    }
    unknownRegister(TYPE, name);
  }

  void writeRegister(std::string_view name, std::uint8_t value) override {
    if (name != "control") unknownRegister(TYPE, name);
    keyboard_.writeControl(value);
  }

  [[nodiscard]] std::uint32_t state(std::string_view name) const override {
    if (name == "requesting") return keyboard_.requesting() ? 1U : 0U;
    if (name == "queued") return static_cast<std::uint32_t>(keyboard_.queued());
    unknownRegister(TYPE, name);
  }

  void setEventListener(std::function<void(std::string_view)> listener) override { listener_ = std::move(listener); }

  bool setKey(std::string_view code, bool down) override {
    const std::optional<std::uint8_t> scanCode = logic::hardware::KeyboardBung::scanCodeFor(code);
    if (!scanCode) return false;
    keyboard_.setKey(*scanCode, down);
    return true;
  }

  void releaseAll() override {
    for (unsigned code = 0; code < SCAN_CODES; ++code) keyboard_.setKey(static_cast<std::uint8_t>(code), false);
  }

  void saveState(hw::StateWriter& out) const override {
    out.section(hw::stateTag("DKBG"));
    keyboard_.saveState(out);
    hw::saveEvent(out, scheduler_, frameEvent_);
  }

  /* 调度器已按存档恢复了时钟，原来登记的事件已经丢弃，这里按原编号重新登记帧时钟。 */
  void loadState(hw::StateReader& in) override {
    in.section(hw::stateTag("DKBG"));
    keyboard_.loadState(in);
    frameEvent_ = hw::loadEvent(in, scheduler_, *this);
  }

 private:
  /* 每帧检测一次按键，再登记下一帧。 */
  void onEvent(hw::MasterTime when, std::uint32_t /*tag*/) override {
    frameEvent_ = scheduler_.scheduleAt(when + framePeriod_, *this, 0);
    keyboard_.pollFrame(true);
  }

  void stopFrameClock() {
    if (frameEvent_ != hw::NO_EVENT) scheduler_.cancel(frameEvent_);
    frameEvent_ = hw::NO_EVENT;
  }

  hw::Scheduler& scheduler_;
  /** 一帧占的主时钟周期数。 */
  hw::MasterTime framePeriod_;
  /** 下一帧检测按键的事件。 */
  hw::EventId frameEvent_{hw::NO_EVENT};
  logic::hardware::KeyboardBung keyboard_;
  /** 卡带脚本的事件监听者。 */
  std::function<void(std::string_view)> listener_;
};

}  /* namespace */

/** 没有选项，只核对路由里读写的寄存器名。 */
std::string checkKeyboardBung(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {}); !problem.empty()) return problem;
  if (!spec.keymap.empty()) return "keyboard-bung 不支持键位表";
  return checkRouteRegisters(spec, {"status", "clear"}, {"control"});
}

/** 创建邦谷 AT 键盘设备。 */
std::unique_ptr<hw::CartridgeDevice> createKeyboardBung(const hw::HardwareDevice& spec,
                                                        const hw::DeviceEnvironment& environment) {
  static_cast<void>(spec);
  return std::make_unique<KeyboardBungDevice>(environment);
}

}  /* namespace ember::bootstrap::hardware */
