/*
 * ------------------------------------------------------------------------
 * 名称：speech-lpc.cpp
 * 说明：设备类型 speech-lpc 的实现，见 speech-lpc.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/speech-lpc.hpp"

#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "bootstrap/hardware/speech-unit.hpp"
#include "logic/hardware/speech-lpc/speech-lpc.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "speech-lpc";
/** 寄存器 ready 读出的位：位 6 为 1 表示芯片还能收下一个字节。 */
constexpr std::uint8_t READY_BIT = 0x40;

/** 选项 variant 的文字换成芯片的接线变体，不认识的当作裕兴。 */
logic::hardware::SpeechLpc::Variant speechVariant(const std::string& name) {
  using Variant = logic::hardware::SpeechLpc::Variant;
  if (name == "subor") return Variant::Subor;
  if (name == "bbg") return Variant::Bbg;
  if (name == "bung") return Variant::Bung;
  if (name == "lingtong") return Variant::Lingtong;
  return Variant::Yuxing;
}

/** 语音芯片设备：把芯片的寄存器按名字公开，输出电平经语音装配件并入机器的声音。 */
class SpeechDevice final : public hw::CartridgeDevice {
 public:
  SpeechDevice(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment)
      : unit_(environment.scheduler, environment.masterClockHz,
              speechVariant(option<std::string>(spec, "variant", "yuxing"))),
        speech_(unit_.chip()) {}

  void reset(bool power) override { unit_.reset(power); }

  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    if (name == "status") return sideEffects ? speech_.read(0).value : speech_.peek(0).value;
    if (name == "ready") return speech_.ready() ? READY_BIT : std::uint8_t{0};
    unknownRegister(TYPE, name);
  }

  void writeRegister(std::string_view name, std::uint8_t value) override {
    if (name == "data") {
      speech_.write(0, value);
    } else if (name == "nibble") {
      speech_.writeNibble(value);
    } else if (name == "pe") {
      speech_.writeNibbleCommand(value);
    } else if (name == "scrambled") {
      speech_.writeScrambledCommand(value);
    } else if (name == "reset") {
      speech_.reset(false);
    } else {
      unknownRegister(TYPE, name);
    }
  }

  [[nodiscard]] std::uint32_t state(std::string_view name) const override {
    if (name == "ended") return speech_.ended() ? 1U : 0U;
    if (name == "pending") return static_cast<std::uint32_t>(speech_.pendingBytes());
    if (name == "playing") return speech_.playing() ? 1U : 0U;
    unknownRegister(TYPE, name);
  }

  void mixAudio(std::vector<float>& samples) override { unit_.mixInto(samples); }

  void saveState(hw::StateWriter& out) const override {
    out.section(hw::stateTag("DSPL"));
    unit_.saveState(out);
  }

  void loadState(hw::StateReader& in) override {
    in.section(hw::stateTag("DSPL"));
    unit_.loadState(in);
  }

 private:
  /** 语音芯片与混音器。 */
  SpeechUnit unit_;
  /** 装配件里的语音芯片。 */
  logic::hardware::SpeechLpc& speech_;
};

}  /* namespace */

/** 先核对选项，再核对路由里读写的寄存器名。 */
std::string checkSpeechLpc(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {"variant"}); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<std::string>(spec, "variant", "文字"); !problem.empty()) return problem;
  const std::string variant = option<std::string>(spec, "variant", "yuxing");
  if (variant != "subor" && variant != "bbg" && variant != "yuxing" && variant != "bung" && variant != "lingtong") {
    return "选项 variant 只能是 subor、bbg、yuxing、bung、lingtong";
  }
  return checkRouteRegisters(spec, {"status", "ready"}, {"data", "nibble", "pe", "scrambled", "reset"});
}

/** 创建语音芯片设备。 */
std::unique_ptr<hw::CartridgeDevice> createSpeechLpc(const hw::HardwareDevice& spec,
                                                     const hw::DeviceEnvironment& environment) {
  return std::make_unique<SpeechDevice>(spec, environment);
}

}  /* namespace ember::bootstrap::hardware */
