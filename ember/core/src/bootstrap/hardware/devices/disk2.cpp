/*
 * ------------------------------------------------------------------------
 * 名称：disk2.cpp
 * 说明：设备类型 disk2 的实现，见 disk2.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/disk2.hpp"

#include <charconv>
#include <optional>
#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "bootstrap/hardware/media-identity.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "logic/hardware/disk2/disk2.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "disk2";
/** 盘片上一个位的时长（秒）与马达关指令之后继续转的时长（秒）。 */
constexpr double BIT_SECONDS = 4e-6;
constexpr double MOTOR_OFF_SECONDS = 1.0;

/** 寄存器名 r0 到 r15 的编号，名字不合格时抛出 std::out_of_range。 */
unsigned registerNumber(std::string_view name) {
  unsigned number = 0;
  if (name.size() >= 2 && name[0] == 'r') {
    const auto [end, error] = std::from_chars(name.data() + 1, name.data() + name.size(), number);
    if (error == std::errc() && end == name.data() + name.size() && number < logic::hardware::Disk2::REGISTER_COUNT) return number;
  }
  unknownRegister(TYPE, name);
}

/** 5.25 英寸软驱控制器设备：盘片留在主机的软驱 A 里。 */
class Disk2Device final : public hw::CartridgeDevice {
 public:
  Disk2Device(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment)
      : bay_(requireBay(environment)),
        disk2_(environment.scheduler, environment.masterClockHz * BIT_SECONDS,
               static_cast<hw::MasterTime>(environment.masterClockHz * MOTOR_OFF_SECONDS),
               option<std::string>(spec, "format", "apple") == "pyramid" ? logic::hardware::disk2::pyramidFormatOf
                                                                          : logic::hardware::disk2::appleFormatOf) {
    bay_.attach(this);
    disk2_.attachDrive(&bay_.drive());
  }

  ~Disk2Device() override { bay_.detach(this); }

  Disk2Device(const Disk2Device&) = delete;
  Disk2Device& operator=(const Disk2Device&) = delete;

  void reset(bool power) override { disk2_.reset(power); }

  /* 控制器的读都会改变读写状态，没有无副作用的读，peek 读出 0。 */
  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    const unsigned number = registerNumber(name);
    if (!sideEffects) return 0;
    return disk2_.read(number).value_or(0);
  }

  void writeRegister(std::string_view name, std::uint8_t value) override { disk2_.write(registerNumber(name), value); }

  [[nodiscard]] std::uint32_t state(std::string_view name) const override {
    if (name == "motor") return disk2_.motorOn() ? 1U : 0U;
    if (name == "track") return disk2_.track();
    if (name == "inserted") return bay_.drive().inserted() ? 1U : 0U;
    if (name == "writeMode") return disk2_.writeMode() ? 1U : 0U;
    unknownRegister(TYPE, name);
  }

  /* 盘片与驱动器的机械状态跟在控制器前面：读档时盘片不同就经介质还原换回存档时的那张。 */
  void saveState(hw::StateWriter& out) const override {
    out.section(hw::stateTag("DDK2"));
    saveFloppyIdentity(out, bay_.drive());
    saveFloppyMechanics(out, bay_.drive());
    disk2_.saveState(out);
  }

  void loadState(hw::StateReader& in) override {
    in.section(hw::stateTag("DDK2"));
    checkFloppyIdentity(in, bay_.drive(), "软驱");
    loadFloppyMechanics(in, bay_.drive());
    disk2_.loadState(in);
  }

 private:
  /** 主机没有软驱时抛出 hardware.floppyUnavailable。 */
  static hw::FloppyBay& requireBay(const hw::DeviceEnvironment& environment) {
    if (environment.floppy == nullptr) {
      throw shared::CoreError(hw::ERROR_FLOPPY_UNAVAILABLE, "这台主机没有软驱，不能创建 5.25 英寸软驱控制器");
    }
    return *environment.floppy;
  }

  /** 主机的软驱接入口。 */
  hw::FloppyBay& bay_;
  logic::hardware::Disk2 disk2_;
};

}  /* namespace */

/** 先核对选项，再核对路由里读写的寄存器名。 */
std::string checkDisk2(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {"format"}); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<std::string>(spec, "format", "文字"); !problem.empty()) return problem;
  const std::string format = option<std::string>(spec, "format", "apple");
  if (format != "apple" && format != "pyramid") return "选项 format 只能是 apple、pyramid";
  return checkRouteRegisters(spec,
                             {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"},
                             {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"});
}

/** 创建 5.25 英寸软驱控制器设备。 */
std::unique_ptr<hw::CartridgeDevice> createDisk2(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment) {
  return std::make_unique<Disk2Device>(spec, environment);
}

}  /* namespace ember::bootstrap::hardware */
