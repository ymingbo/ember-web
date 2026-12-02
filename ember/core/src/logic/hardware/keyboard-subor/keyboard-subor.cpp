/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-subor.cpp
 * 说明：小霸王 167 系列卡带矩阵键盘的实现：扫描组推进与键位表。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-26
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/keyboard-subor/keyboard-subor.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace ember::logic::hardware {

namespace {

/** 写 $4016 的命令。 */
constexpr std::uint8_t CMD_RESET = 0x05;
constexpr std::uint8_t CMD_NEXT = 0x04;
constexpr std::uint8_t CMD_HALF = 0x06;

/** 一个键位：PC 的键位名（KeyboardEvent.code）与它在矩阵里的位置。 */
struct KeyPosition {
  const char* code;
  std::uint8_t group;
  /** 读 $4017 时的位号，1 到 4。 */
  std::uint8_t bit;
  /** 属于高半还是低半。 */
  bool high;
};

/**
 * 键位表：照 FCEUX 定制版 Simulate/KeyBoardSubor.h 的 bOut == FALSE 那一边，
 * 也就是按真机键盘排布的那一套。每组的低半与高半各 4 个键，占 $4017 的位 1-4。
 */
const std::vector<KeyPosition>& keyTable() {
  static const std::vector<KeyPosition> table = {
      // 第 1 组：低半 F2 E 5 V，高半 4 G F C
      {"F2", 1, 1, false}, {"KeyE", 1, 2, false}, {"Digit5", 1, 3, false}, {"KeyV", 1, 4, false},
      {"Digit4", 1, 1, true}, {"KeyG", 1, 2, true}, {"KeyF", 1, 3, true}, {"KeyC", 1, 4, true},
      // 第 2 组：低半 F1 W 3 X，高半 2 D S End
      {"F1", 2, 1, false}, {"KeyW", 2, 2, false}, {"Digit3", 2, 3, false}, {"KeyX", 2, 4, false},
      {"Digit2", 2, 1, true}, {"KeyD", 2, 2, true}, {"KeyS", 2, 3, true}, {"End", 2, 4, true},
      // 第 3 组：低半 F8 PageUp Delete Home，高半 Insert Backspace PageDown ArrowRight
      {"F8", 3, 1, false}, {"PageUp", 3, 2, false}, {"Delete", 3, 3, false}, {"Home", 3, 4, false},
      {"Insert", 3, 1, true}, {"Backspace", 3, 2, true}, {"PageDown", 3, 3, true}, {"ArrowRight", 3, 4, true},
      // 第 4 组：低半 F5 O 0 Period，高半 9 I L Comma
      {"F5", 4, 1, false}, {"KeyO", 4, 2, false}, {"Digit0", 4, 3, false}, {"Period", 4, 4, false},
      {"Digit9", 4, 1, true}, {"KeyI", 4, 2, true}, {"KeyL", 4, 3, true}, {"Comma", 4, 4, true},
      // 第 5 组：低半 F7 BracketLeft Backslash ArrowDown，高半 BracketRight Enter ArrowUp ArrowLeft
      {"F7", 5, 1, false}, {"BracketLeft", 5, 2, false}, {"Backslash", 5, 3, false}, {"ArrowDown", 5, 4, false},
      {"BracketRight", 5, 1, true}, {"Enter", 5, 2, true}, {"NumpadEnter", 5, 2, true}, {"ArrowUp", 5, 3, true}, {"ArrowLeft", 5, 4, true},
      // 第 6 组：低半 Escape A 1 ControlLeft，高半 KeyQ CapsLock Z Pause
      {"Escape", 6, 1, false}, {"KeyA", 6, 2, false}, {"Digit1", 6, 3, false}, {"ControlLeft", 6, 4, false},
      {"ControlRight", 6, 4, false},
      {"KeyQ", 6, 1, true}, {"CapsLock", 6, 2, true}, {"KeyZ", 6, 3, true}, {"Pause", 6, 4, true},
      // 第 7 组：低半 F4 U 8 J，高半 7 Y K M
      {"F4", 7, 1, false}, {"KeyU", 7, 2, false}, {"Digit8", 7, 3, false}, {"KeyJ", 7, 4, false},
      {"Digit7", 7, 1, true}, {"KeyY", 7, 2, true}, {"KeyK", 7, 3, true}, {"KeyM", 7, 4, true},
      // 第 8 组：低半 F6 P Equal ShiftLeft，高半 Minus Semicolon Quote Slash
      {"F6", 8, 1, false}, {"KeyP", 8, 2, false}, {"Equal", 8, 3, false}, {"ShiftLeft", 8, 4, false},
      {"ShiftRight", 8, 4, false},
      {"Minus", 8, 1, true}, {"Semicolon", 8, 2, true}, {"Quote", 8, 3, true}, {"Slash", 8, 4, true},
      // 第 9 组：低半 F3 R 6 B，高半 T H N Space
      {"F3", 9, 1, false}, {"KeyR", 9, 2, false}, {"Digit6", 9, 3, false}, {"KeyB", 9, 4, false},
      {"KeyT", 9, 1, true}, {"KeyH", 9, 2, true}, {"KeyN", 9, 3, true}, {"Space", 9, 4, true},
      // 第 11 组：低半 F12 Numpad1 Numpad2 Numpad8，高半 Numpad4 Numpad7 F11 AltLeft
      {"F12", 11, 1, false}, {"Numpad1", 11, 2, false}, {"Numpad2", 11, 3, false}, {"Numpad8", 11, 4, false},
      {"Numpad4", 11, 1, true}, {"Numpad7", 11, 2, true}, {"F11", 11, 3, true}, {"AltLeft", 11, 4, true},
      // 第 12 组：低半 F10 Numpad5 Divide NumLock，高半 Subtract Add Multiply Numpad9
      {"F10", 12, 1, false}, {"Numpad5", 12, 2, false}, {"Divide", 12, 3, false}, {"NumLock", 12, 4, false},
      {"Subtract", 12, 1, true}, {"Add", 12, 2, true}, {"Multiply", 12, 3, true}, {"Numpad9", 12, 4, true},
      // 第 13 组：低半 F9 Numpad3 NumpadDecimal Numpad0，高半 Backquote Numpad6 AltRight Tab
      {"F9", 13, 1, false}, {"Numpad3", 13, 2, false}, {"NumpadDecimal", 13, 3, false}, {"Numpad0", 13, 4, false},
      {"Backquote", 13, 1, true}, {"Numpad6", 13, 2, true}, {"AltRight", 13, 3, true}, {"Tab", 13, 4, true}};
  return table;
}

/** 键位名到矩阵位置的索引（一个键位名可能不止一个位置）。 */
const std::unordered_multimap<std::string_view, const KeyPosition*>& keyIndex() {
  static const auto index = [] {
    std::unordered_multimap<std::string_view, const KeyPosition*> result;
    for (const KeyPosition& position : keyTable()) result.emplace(position.code, &position);
    return result;
  }();
  return index;
}

}  // namespace

void KeyboardSubor::write(std::uint8_t value) {
  if (value == CMD_RESET) {
    group_ = 0;
    highHalf_ = false;
    enabled_ = true;
    return;
  }
  if (value == CMD_NEXT) {
    group_ = (group_ + 1) % (GROUPS + 1);
    highHalf_ = !highHalf_;
    enabled_ = true;
    return;
  }
  if (value == CMD_HALF) {
    highHalf_ = !highHalf_;
    enabled_ = true;
    return;
  }
  // 其他命令（含写 0 关掉手柄选通）不改变状态。
}

std::uint8_t KeyboardSubor::read() const {
  /*
   * 照 FCEUX 定制版 Simulate/KeyBoardSubor.h 的 OnRead：
   * 读出以 0xFF 起始，只有按下的键才把对应位清 0，没按下的位保持 1。
   * 未复位（没写过 $05）时不驱动数据线，读出 0xFF。
   * 第 0 组是复位态，第 10 组整组无键，都读出 0xFF。
   */
  if (!enabled_) return 0xFF;
  // 第 0 组是复位态，读出 0xFF。
  if (group_ == 0) return 0xFF;
  // 第 10 组整组无键，原版把位 1-4 全清 0（读出全 0）。
  if (group_ == 10) return static_cast<std::uint8_t>(0xFF & ~DATA_MASK);
  const std::uint8_t pressed = static_cast<std::uint8_t>((groups_[group_] >> (highHalf_ ? 4 : 0)) & 0x0F);
  return static_cast<std::uint8_t>(0xFF & ~(pressed << 1));
}

bool KeyboardSubor::setKey(std::string_view code, bool down) {
  const auto [first, last] = keyIndex().equal_range(code);
  if (first == last) return false;
  for (auto it = first; it != last; ++it) {
    const KeyPosition& position = *it->second;
    const std::uint8_t mask = static_cast<std::uint8_t>(1U << ((position.high ? 4 : 0) + position.bit - 1));
    groups_[position.group] = down ? static_cast<std::uint8_t>(groups_[position.group] | mask)
                                   : static_cast<std::uint8_t>(groups_[position.group] & ~mask);
  }
  return true;
}

void KeyboardSubor::reset() {
  group_ = 0;
  highHalf_ = false;
  enabled_ = false;
}

}  // namespace ember::logic::hardware
