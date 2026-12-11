/*
 * ------------------------------------------------------------------------
 * 名称：scanned-keyboard.hpp
 * 说明：接在输入口上的扫描式键盘设备：写 $4016 选行列，
 *       读 $4017 的几位得到键状态；各种键盘共用这一份包装。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：键盘模块要有 write、read、setKey、releaseAll、
 *       reset 与 DATA_MASK；读会推进扫描位置的键盘还要有
 *       peek（无副作用的读）；Traits 给出设备类型名与状态读取：
 *       TYPE（设备类型名）、state(键盘, 状态名)。
 *       寄存器：scan（写，对应写 $4016）、data（读，对应读 $4017）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "bootstrap/hardware/ports/keyboard-lines.hpp"
#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"

namespace ember::bootstrap::hardware {

/** 扫描式键盘设备，Keyboard 是键盘模块，Traits 描述这种键盘的设备类型名与状态。 */
template <typename Keyboard, typename Traits>
class ScannedKeyboardDevice final : public contracts::hardware::PortDevice {
 public:
  /**
   * @param spec 设备声明，取键位表。
   * @param keyboard 键盘模块；有扫描写法等配置的键盘由调用方配好后传入。
   */
  explicit ScannedKeyboardDevice(const contracts::hardware::HardwareDevice& spec,
                                 Keyboard keyboard = Keyboard())
      : keyboard_(keyboard), lines_(keyboard_), keymap_(spec.keymap) {}

  ScannedKeyboardDevice(const ScannedKeyboardDevice&) = delete;
  ScannedKeyboardDevice& operator=(const ScannedKeyboardDevice&) = delete;

  void reset(bool power) override {
    static_cast<void>(power);
    keyboard_.reset();
  }

  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    if (name != "data") unknownRegister(Traits::TYPE, name);
    /* 读会推进扫描位置的键盘提供 peek，无副作用的读用它；其他键盘的 read 本来就不改变状态。 */
    if constexpr (requires(const Keyboard& keyboard) { keyboard.peek(); }) {
      if (!sideEffects) return keyboard_.peek();
    }
    return keyboard_.read();
  }

  void writeRegister(std::string_view name, std::uint8_t value) override {
    if (name != "scan") unknownRegister(Traits::TYPE, name);
    keyboard_.write(value);
  }

  [[nodiscard]] std::uint32_t state(std::string_view name) const override {
    return Traits::state(keyboard_, name);
  }

  void write(std::uint16_t address, std::uint8_t value) override { lines_.write(address, value); }

  contracts::hardware::BusRead read(std::uint16_t address) override { return lines_.read(address); }

  bool setKey(std::string_view code, bool down) override {
    return keyboard_.setKey(keymap_.resolve(code), down);
  }

  void releaseAll() override { keyboard_.releaseAll(); }

  void saveState(contracts::hardware::StateWriter& out) const override { keyboard_.saveState(out); }

  void loadState(contracts::hardware::StateReader& in) override { keyboard_.loadState(in); }

 private:
  /** 键盘。 */
  Keyboard keyboard_;
  /** 键盘在输入口上的信号线。 */
  KeyboardLines<Keyboard> lines_;
  /** 键位表。 */
  KeyMap keymap_;
};

/**
 * 检查键位表里的目标键位都在键盘上。
 *
 * @param spec 设备声明。
 * @param probe 按声明配好的键盘（键位表随配置变化时要传入），只用来试按。
 * @return 合格返回空字符串，否则返回说明。
 */
template <typename Keyboard>
std::string checkKeymap(const contracts::hardware::HardwareDevice& spec, Keyboard probe = Keyboard()) {
  for (const auto& [from, to] : spec.keymap) {
    if (!probe.setKey(to, true)) {
      return "键位表里的 " + from + " 对应的键位 " + to + " 不在这个键盘上";
    }
  }
  return {};
}

}  /* namespace ember::bootstrap::hardware */
