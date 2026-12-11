/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-xt.cpp
 * 说明：设备类型 keyboard-xt 的实现，见 keyboard-xt.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：键位表由键盘模块自带，清单的 keymap 不支持。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/keyboard-xt.hpp"

#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "bootstrap/hardware/input-port.hpp"
#include "logic/hardware/keyboard-xt/keyboard-xt.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "keyboard-xt";

/** XT 键盘设备。 */
class KeyboardXtDevice final : public hw::PortDevice {
 public:
  explicit KeyboardXtDevice(const hw::DeviceEnvironment& environment)
      : scheduler_(environment.scheduler), framePeriod_(static_cast<hw::MasterTime>(environment.masterClockHz / environment.framesPerSecond)) {}

  void reset(bool power) override {
    static_cast<void>(power);
    keyboard_.reset();
    synced_ = false;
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
    if (address != PORT_4016_ADDRESS) return;
    syncIfDue();
    keyboard_.write(value);
  }

  hw::BusRead read(std::uint16_t address) override {
    syncIfDue();
    std::uint8_t value = 0;
    if (address == PORT_4016_ADDRESS) value = keyboard_.read4016();
    else if (address == PORT_4017_ADDRESS) value = keyboard_.read4017();
    return value != 0 ? hw::driveBus(value, value) : hw::releaseBus();
  }

  bool setKey(std::string_view code, bool down) override { return keyboard_.setKey(code, down); }

  void releaseAll() override { keyboard_.releaseAll(); }

  void saveState(hw::StateWriter& out) const override {
    out.section(hw::stateTag("DKXT"));
    keyboard_.saveState(out);
    out.i64(lastSync_);
    out.boolean(synced_);
  }

  void loadState(hw::StateReader& in) override {
    in.section(hw::stateTag("DKXT"));
    keyboard_.loadState(in);
    lastSync_ = in.i64();
    synced_ = in.boolean();
  }

 private:
  /** 距上一次同步过了一帧的时间（或还没同步过）就同步一次。 */
  void syncIfDue() {
    const hw::MasterTime now = scheduler_.now();
    if (synced_ && now - lastSync_ < framePeriod_) return;
    keyboard_.sync();
    lastSync_ = now;
    synced_ = true;
  }

  hw::Scheduler& scheduler_;
  hw::MasterTime framePeriod_;
  hw::MasterTime lastSync_{0};
  bool synced_{false};
  logic::hardware::KeyboardXt keyboard_;
};

}  /* namespace */

/** 没有选项。 */
std::string checkKeyboardXt(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {}); !problem.empty()) return problem;
  if (!spec.keymap.empty()) return "keyboard-xt 不支持键位表";
  return {};
}

/** 创建 XT 键盘设备。 */
std::unique_ptr<hw::PortDevice> createKeyboardXt(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment) {
  static_cast<void>(spec);
  return std::make_unique<KeyboardXtDevice>(environment);
}

}  /* namespace ember::bootstrap::hardware */
