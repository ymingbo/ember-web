/*
 * ------------------------------------------------------------------------
 * 名称：fc-expansion-port.hpp
 * 说明：经典 FC 的 $4016-$4017：在手柄口与 APU 帧计数器之上，加上 Family BASIC 数据录音机（磁带机）与 Family BASIC 键盘的信号线。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：磁带接线：写 $4016 位 0 是送给磁带的 1 位信号，位 2 是读回使能（为 0 时读回恒为 0，与键盘的使能位是同一位）；
 *       读 $4016 位 1 是磁带送回的 1 位信号；键盘接线：写 $4016 整个字节给键盘，读 $4017 位 1-4 是键状态，键盘接上时才驱动这几位；
 *       手柄口与 APU 的处理原样交给 PadApuPort，本设备只叠加这两个外设；
 *       外设模块与手柄口模块互不引用，只在主机装配里经本设备接在一起；peek 保持默认（不驱动数据线），读磁带信号要推进磁带机，不是无副作用的。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>

#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "logic/hardware/keyboard-fc/keyboard-fc.hpp"
#include "logic/hardware/keyboard-subor/keyboard-subor.hpp"

namespace ember::bootstrap {

/** $4016-$4017 的外设接口。 */
class FcExpansionPort final : public contracts::hardware::BusDevice {
 public:
  /** 接哪种键盘。 */
  enum class KeyboardKind {
    /** 没接键盘。 */
    None,
    /** Family BASIC 键盘（HVC-007）。 */
    FamilyBasic,
    /** 小霸王 167 系列卡带的矩阵键盘。 */
    Subor,
  };

  /**
   * @param padApu 手柄口与 APU 的转接设备。
   * @param tape 磁带机的信号线。
   * @param keyboard Family BASIC 键盘；接上之前（connectKeyboard）读写都不碰它。
   * @param suborKeyboard 小霸王矩阵键盘；接上之前读写都不碰它。
   */
  FcExpansionPort(contracts::hardware::BusDevice& padApu, contracts::hardware::TapeLine& tape, logic::hardware::KeyboardFc& keyboard,
                  logic::hardware::KeyboardSubor& suborKeyboard)
      : padApu_(padApu), tape_(tape), keyboard_(keyboard), suborKeyboard_(suborKeyboard) {}

  /** 接上或拔下 Family BASIC 键盘；拔下时键盘的行列计数器复位。接它时小霸王键盘自动断开。 */
  void connectKeyboard(bool connected) { connectKeyboard(connected ? KeyboardKind::FamilyBasic : KeyboardKind::None); }

  /**
   * 接上指定种别的键盘；换种类或拔下时两种键盘的行列计数器都复位。
   *
   * 复位只清扫描状态（组号、半区、使能），不清用户已经按下的键：
   * 小霸王键盘是按卡带首次写 $4016=$05 才接上的，接入之前用户按的键
   * 已经送进来了，清掉就等于没按过。
   */
  void connectKeyboard(KeyboardKind kind) {
    keyboardKind_ = kind;
    keyboard_.reset();
    suborKeyboard_.reset();
  }

  [[nodiscard]] bool keyboardConnected() const { return keyboardKind_ != KeyboardKind::None; }

  [[nodiscard]] KeyboardKind keyboardKind() const { return keyboardKind_; }

  contracts::hardware::BusRead read(std::uint16_t address) override {
    contracts::hardware::BusRead result = padApu_.read(address);
    if (address == TAPE_ADDRESS) {
      if (tapeReadable_ && tape_.level()) result.value = static_cast<std::uint8_t>(result.value | TAPE_INPUT_BIT);
      result.drivenMask = static_cast<std::uint8_t>(result.drivenMask | TAPE_INPUT_BIT);
    } else if (address == KEYBOARD_ADDRESS && keyboardKind_ != KeyboardKind::None) {
      if (keyboardKind_ == KeyboardKind::FamilyBasic) {
        // Family BASIC 键盘只驱动位 1-4，与手柄口的值合并（上游实现如此）。
        const std::uint8_t data = keyboard_.read();
        result.value = static_cast<std::uint8_t>(result.value | data);
        result.drivenMask = static_cast<std::uint8_t>(result.drivenMask | logic::hardware::KeyboardFc::DATA_MASK);
      } else {
        /*
         * 小霸王矩阵键盘驱动 $4017 的位 1-4：按下的键清 0，没按下的保持 1。
         * 其余位（位 0 与位 5-7）仍取手柄口的值，与 Family BASIC 键盘同一种合成方式。
         * FCEUX 定制版里键盘接管整个读值，但那里 $4016/$4017 读的是同一处；
         * 这里只把键盘负责的位 1-4 换掉，其余位不动。
         */
        /*
         * 只有键盘已经进入扫描态（卡带写过 $05/$04/$06）才覆盖位 1-4。
         *
         * 键盘接上不等于卡带在用键盘：SuporV40、英语词霸这类卡在菜单里用
         * 手柄操作，$4017 的位 1-4 就是手柄的 B/A/Select/Start。如果键盘
         * 一接上就无条件覆盖，手柄读回全 1，按键全部失灵。
         */
        if (suborKeyboard_.scanning()) {
          const std::uint8_t data = suborKeyboard_.read();
          const std::uint8_t mask = logic::hardware::KeyboardSubor::DATA_MASK;
          result.value = static_cast<std::uint8_t>((result.value & ~mask) | (data & mask));
          result.drivenMask = static_cast<std::uint8_t>(result.drivenMask | mask);
        }
      }
    }
    return result;
  }

  void write(std::uint16_t address, std::uint8_t value) override {
    padApu_.write(address, value);
    if (address == TAPE_ADDRESS) {
      tape_.drive((value & TAPE_OUTPUT_BIT) != 0);
      tapeReadable_ = (value & TAPE_ENABLE_BIT) != 0;
      /*
       * 键盘接上之后，$4016 的写同时要送给手柄口（选通）和键盘（扫描命令）。
       * padApu_.write() 在函数开头已经调用过，这里只补键盘一侧。
       *
       * 小霸王键盘由装载卡带时按 mapper 号直接接上（见 ember_load_rom），
       * 不在这里做惰性接入：惰性接入会让首次写 $05 之前的按键全部丢失，
       * 而且接上后无法退回手柄选通状态，容易把普通手柄的读写也搅乱。
       */
      if (keyboardKind_ == KeyboardKind::FamilyBasic) {
        keyboard_.write(value);
      } else if (keyboardKind_ == KeyboardKind::Subor) {
        suborKeyboard_.write(value);
      }
    }
  }

 private:
  static constexpr std::uint16_t TAPE_ADDRESS = 0x4016;
  static constexpr std::uint16_t KEYBOARD_ADDRESS = 0x4017;
  static constexpr std::uint8_t TAPE_OUTPUT_BIT = 0x01;
  static constexpr std::uint8_t TAPE_ENABLE_BIT = 0x04;
  static constexpr std::uint8_t TAPE_INPUT_BIT = 0x02;

  contracts::hardware::BusDevice& padApu_;
  contracts::hardware::TapeLine& tape_;
  logic::hardware::KeyboardFc& keyboard_;
  logic::hardware::KeyboardSubor& suborKeyboard_;
  KeyboardKind keyboardKind_{KeyboardKind::None};
  /** 读回使能：最近一次写 $4016 的位 2。 */
  bool tapeReadable_{false};
};

}  // namespace ember::bootstrap
