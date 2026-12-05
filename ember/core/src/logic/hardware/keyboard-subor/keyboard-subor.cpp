/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-subor.cpp
 * 说明：小霸王式半边矩阵键盘的实现：扫描控制、两张键位表与接线换算。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-17
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/keyboard-subor/keyboard-subor.hpp"

#include <span>

namespace ember::logic::hardware {

namespace {

/* 写 $4016 的值：位 2 为 1 才是扫描控制。 */
constexpr std::uint8_t BIT_SCAN = 0x04;constexpr std::uint8_t BIT_STROBE = 0x01;
constexpr std::uint8_t BIT_HALF = 0x02;constexpr std::uint8_t SCAN_RESET = 0x05;
constexpr std::uint8_t SCAN_NEXT_POSITION = 0x04;
constexpr std::uint8_t SCAN_TOGGLE_HALF = 0x06;

/** 半边的下标。 */
constexpr unsigned FIRST_HALF = 0;
constexpr unsigned SECOND_HALF = 1;

/** “扩展键盘”标志：位置 10 后半边的第 1 个键。 */
constexpr unsigned EXTENDED_FLAG_POSITION = 10;
constexpr std::uint8_t EXTENDED_FLAG_KEYS = 0x01;

/* 小霸王键位表里会随接线换位的键：都在前半边。 */
constexpr unsigned ALT_POSITION = 11;
constexpr unsigned ALT_BIT = 0;
constexpr unsigned PAUSE_POSITION = 13;
constexpr unsigned PAUSE_BIT = 2;
constexpr unsigned SECOND_SPACE_BIT = 3;
constexpr unsigned END_POSITION = 2;
constexpr unsigned END_BIT = 3;

/** 一个键位：PC 的键位名（KeyboardEvent.code）与它在矩阵里的位置。 */
struct KeyPosition {
  const char* code;
  /** 扫描位置，1 到 13。 */
  std::uint8_t position;
  /** 0 前半边，1 后半边。 */
  std::uint8_t half;
  /** 半边里的键序号，0 到 3，对应 $4017 的位 1 到 4。 */
  std::uint8_t bit;
};

/** 小霸王键位表：位置 10 没有键位名（见“扩展键盘”标志）。 */
constexpr KeyPosition SUBOR_KEYS[] = {
    {"Digit4", 1, 0, 0}, {"KeyG", 1, 0, 1}, {"KeyF", 1, 0, 2}, {"KeyC", 1, 0, 3},
    {"F2", 1, 1, 0}, {"KeyE", 1, 1, 1}, {"Digit5", 1, 1, 2}, {"KeyV", 1, 1, 3},
    {"Digit2", 2, 0, 0}, {"KeyD", 2, 0, 1}, {"KeyS", 2, 0, 2}, {"End", 2, 0, 3},
    {"F1", 2, 1, 0}, {"KeyW", 2, 1, 1}, {"Digit3", 2, 1, 2}, {"KeyX", 2, 1, 3},
    {"Insert", 3, 0, 0}, {"Backspace", 3, 0, 1}, {"PageDown", 3, 0, 2}, {"ArrowRight", 3, 0, 3},
    {"F8", 3, 1, 0}, {"PageUp", 3, 1, 1}, {"Delete", 3, 1, 2}, {"Home", 3, 1, 3},
    {"Digit9", 4, 0, 0}, {"KeyI", 4, 0, 1}, {"KeyL", 4, 0, 2}, {"Comma", 4, 0, 3},
    {"F5", 4, 1, 0}, {"KeyO", 4, 1, 1}, {"Digit0", 4, 1, 2}, {"Period", 4, 1, 3},
    {"BracketRight", 5, 0, 0}, {"Enter", 5, 0, 1}, {"ArrowUp", 5, 0, 2}, {"ArrowLeft", 5, 0, 3},
    {"F7", 5, 1, 0}, {"BracketLeft", 5, 1, 1}, {"Backslash", 5, 1, 2}, {"ArrowDown", 5, 1, 3},
    {"KeyQ", 6, 0, 0}, {"CapsLock", 6, 0, 1}, {"KeyZ", 6, 0, 2}, {"Tab", 6, 0, 3},
    {"Escape", 6, 1, 0}, {"KeyA", 6, 1, 1}, {"Digit1", 6, 1, 2}, {"ControlLeft", 6, 1, 3},
    {"Digit7", 7, 0, 0}, {"KeyY", 7, 0, 1}, {"KeyK", 7, 0, 2}, {"KeyM", 7, 0, 3},
    {"F4", 7, 1, 0}, {"KeyU", 7, 1, 1}, {"Digit8", 7, 1, 2}, {"KeyJ", 7, 1, 3},
    {"Minus", 8, 0, 0}, {"Semicolon", 8, 0, 1}, {"Quote", 8, 0, 2}, {"Slash", 8, 0, 3},
    {"F6", 8, 1, 0}, {"KeyP", 8, 1, 1}, {"Equal", 8, 1, 2}, {"ShiftLeft", 8, 1, 3}, {"ShiftRight", 8, 1, 3},
    {"KeyT", 9, 0, 0}, {"KeyH", 9, 0, 1}, {"KeyN", 9, 0, 2}, {"Space", 9, 0, 3},
    {"F3", 9, 1, 0}, {"KeyR", 9, 1, 1}, {"Digit6", 9, 1, 2}, {"KeyB", 9, 1, 3},
    {"AltLeft", 11, 0, 0}, {"Numpad4", 11, 0, 1}, {"Numpad7", 11, 0, 2}, {"F11", 11, 0, 3},
    {"F12", 11, 1, 0}, {"Numpad1", 11, 1, 1}, {"Numpad2", 11, 1, 2}, {"Numpad8", 11, 1, 3},
    {"NumpadSubtract", 12, 0, 0}, {"NumpadAdd", 12, 0, 1}, {"NumpadMultiply", 12, 0, 2}, {"Numpad9", 12, 0, 3},
    {"F10", 12, 1, 0}, {"Numpad5", 12, 1, 1}, {"NumpadDivide", 12, 1, 2}, {"NumLock", 12, 1, 3},
    {"Backquote", 13, 0, 0}, {"Numpad6", 13, 0, 1}, {"Pause", 13, 0, 2}, {"Space", 13, 0, 3},
    {"F9", 13, 1, 0}, {"Numpad3", 13, 1, 1}, {"NumpadDecimal", 13, 1, 2}, {"Numpad0", 13, 1, 3}};

/** 步步高键位表：位置 10 没有键位名（见“扩展键盘”标志）。 */
constexpr KeyPosition BBG_KEYS[] = {
    {"Digit4", 1, 0, 0}, {"KeyG", 1, 0, 1}, {"KeyF", 1, 0, 2}, {"KeyC", 1, 0, 3},
    {"F2", 1, 1, 0}, {"KeyE", 1, 1, 1}, {"Digit5", 1, 1, 2}, {"KeyV", 1, 1, 3},
    {"Digit2", 2, 0, 0}, {"KeyD", 2, 0, 1}, {"KeyS", 2, 0, 2}, {"End", 2, 0, 3},
    {"F1", 2, 1, 0}, {"KeyW", 2, 1, 1}, {"Digit3", 2, 1, 2}, {"KeyX", 2, 1, 3},
    {"Insert", 3, 0, 0}, {"Backspace", 3, 0, 1}, {"PageDown", 3, 0, 2}, {"ArrowRight", 3, 0, 3},
    {"F8", 3, 1, 0}, {"PageUp", 3, 1, 1}, {"Delete", 3, 1, 2}, {"Home", 3, 1, 3},
    {"Digit9", 4, 0, 0}, {"KeyI", 4, 0, 1}, {"KeyL", 4, 0, 2}, {"Comma", 4, 0, 3},
    {"F5", 4, 1, 0}, {"KeyO", 4, 1, 1}, {"Digit0", 4, 1, 2}, {"Period", 4, 1, 3},
    {"BracketRight", 5, 0, 0}, {"Enter", 5, 0, 1}, {"NumpadEnter", 5, 0, 1}, {"ArrowUp", 5, 0, 2},
    {"ArrowLeft", 5, 0, 3},
    {"F7", 5, 1, 0}, {"BracketLeft", 5, 1, 1}, {"Backslash", 5, 1, 2}, {"ArrowDown", 5, 1, 3},
    {"KeyQ", 6, 0, 0}, {"CapsLock", 6, 0, 1}, {"KeyZ", 6, 0, 2}, {"Pause", 6, 0, 3},
    {"Escape", 6, 1, 0}, {"KeyA", 6, 1, 1}, {"Digit1", 6, 1, 2}, {"ControlLeft", 6, 1, 3},
    {"ControlRight", 6, 1, 3},
    {"Digit7", 7, 0, 0}, {"KeyY", 7, 0, 1}, {"KeyK", 7, 0, 2}, {"KeyM", 7, 0, 3},
    {"F4", 7, 1, 0}, {"KeyU", 7, 1, 1}, {"Digit8", 7, 1, 2}, {"KeyJ", 7, 1, 3},
    {"Minus", 8, 0, 0}, {"Semicolon", 8, 0, 1}, {"Quote", 8, 0, 2}, {"Slash", 8, 0, 3},
    {"F6", 8, 1, 0}, {"KeyP", 8, 1, 1}, {"Equal", 8, 1, 2}, {"ShiftLeft", 8, 1, 3}, {"ShiftRight", 8, 1, 3},
    {"KeyT", 9, 0, 0}, {"KeyH", 9, 0, 1}, {"KeyN", 9, 0, 2}, {"Space", 9, 0, 3},
    {"F3", 9, 1, 0}, {"KeyR", 9, 1, 1}, {"Digit6", 9, 1, 2}, {"KeyB", 9, 1, 3},
    {"Numpad4", 11, 0, 1}, {"Numpad7", 11, 0, 2}, {"F11", 11, 0, 3},
    {"F12", 11, 1, 0}, {"Numpad1", 11, 1, 1}, {"Numpad2", 11, 1, 2}, {"Numpad8", 11, 1, 3},
    {"NumpadSubtract", 12, 0, 0}, {"NumpadAdd", 12, 0, 1}, {"NumpadMultiply", 12, 0, 2}, {"Numpad9", 12, 0, 3},
    {"F10", 12, 1, 0}, {"Numpad5", 12, 1, 1}, {"NumpadDivide", 12, 1, 2}, {"NumLock", 12, 1, 3},
    {"Backquote", 13, 0, 0}, {"Numpad6", 13, 0, 1}, {"AltLeft", 13, 0, 2}, {"AltRight", 13, 0, 2},
    {"Tab", 13, 0, 3},
    {"F9", 13, 1, 0}, {"Numpad3", 13, 1, 1}, {"NumpadDecimal", 13, 1, 2}, {"Numpad0", 13, 1, 3}};

/** 键位表。 */
std::span<const KeyPosition> keyTable(KeyboardSubor::KeyTable table) {
  if (table == KeyboardSubor::KeyTable::Bbg) return BBG_KEYS;
  return SUBOR_KEYS;
}

}  /* namespace */

KeyboardSubor::KeyboardSubor(KeyTable table) : table_(table), pressed_(keyTable(table).size(), false) {
  rebuildMatrix();
}

/** 换接线方式：扫描位置回到起点，按新接线重建矩阵。 */
void KeyboardSubor::setLayout(Layout layout, bool altAtEnd) {
  layout_ = layout;
  altAtEnd_ = altAtEnd;
  reset();
  rebuildMatrix();
}

void KeyboardSubor::reset() {
  position_ = 0;
  firstHalf_ = false;
  strobe_ = false;
  halfLineHigh_ = false;
  row_ = 0;
}

/**
 * 完整接线按两条线的边沿扩描：位 0 从 1 变 0 回到位置 1 的前半边，位 1 从 1 变 0 位置加 1
 * （过了位置 13 回到位置 1），位 1 为 1 时读后半边。固件先写 $04 再写 $06 与先写 $06 再写 $04
 * 都能扩描，后一种不会先让位置加 1。
 */
void KeyboardSubor::writeByEdges(std::uint8_t value) {
  const bool strobe = (value & BIT_STROBE) != 0;
  if (strobe_ && !strobe) {
    row_ = 0;
    halfLineHigh_ = false;
  }
  strobe_ = strobe;
  const bool wasHigh = halfLineHigh_;
  halfLineHigh_ = (value & BIT_HALF) != 0;
  if (wasHigh && !halfLineHigh_) row_ = (row_ + 1) % POSITIONS;
  position_ = row_ + 1;
  firstHalf_ = !halfLineHigh_;
}

/** 写 $4016：$05 回到起点，$04 位置加 1 并翻转半边（过了最后一个位置回到 0），$06 只翻转半边。 */
void KeyboardSubor::write(std::uint8_t value) {
  if ((value & BIT_SCAN) == 0) return;
  if (layout_ == Layout::Full || layout_ == Layout::FullAltAtPause) {
    writeByEdges(value);
    return;
  }
  if (value == SCAN_RESET) {
    firstHalf_ = false;
    position_ = 0;
  } else if (value == SCAN_NEXT_POSITION) {
    if (++position_ > lastPosition()) position_ = 0;
    firstHalf_ = !firstHalf_;
  } else if (value == SCAN_TOGGLE_HALF) {
    firstHalf_ = !firstHalf_;
  }
}

/** 读 $4017：位置 1 到 13 上当前半边的 4 个键放在位 1-4（按下为 0），位置 0 读出全部松开。 */
std::uint8_t KeyboardSubor::read() const {
  std::uint8_t value = DATA_MASK;
  if (position_ >= 1 && position_ <= POSITIONS) {
    const std::uint8_t down = matrix_[position_][firstHalf_ ? FIRST_HALF : SECOND_HALF];
    value = static_cast<std::uint8_t>(value & ~(down << 1));
  }
  return value;
}

/** 按键位表找到所有对应的位置（左右 Shift、两处空格等）。 */
bool KeyboardSubor::setKey(std::string_view code, bool down) {
  bool found = false;
  const std::span<const KeyPosition> table = keyTable(table_);
  for (std::size_t index = 0; index < table.size(); ++index) {
    if (code == table[index].code) {
      pressed_[index] = down;
      found = true;
    }
  }
  if (found) rebuildMatrix();
  return found;
}

void KeyboardSubor::releaseAll() {
  pressed_.assign(pressed_.size(), false);
  rebuildMatrix();
}

unsigned KeyboardSubor::lastPosition() const {
  return layout_ == Layout::Reduced ? REDUCED_POSITIONS : POSITIONS;
}

/** 由按下的键位算出矩阵，再按接线把 Alt、Pause 换位，最后放上“扩展键盘”标志。 */
void KeyboardSubor::rebuildMatrix() {
  for (auto& position : matrix_) position.fill(0);
  if (layout_ != Layout::FullAltAtPause) matrix_[EXTENDED_FLAG_POSITION][SECOND_HALF] = EXTENDED_FLAG_KEYS;
  const bool altSwapped = layout_ == Layout::Extended || layout_ == Layout::FullAltAtPause;
  const std::span<const KeyPosition> table = keyTable(table_);
  for (std::size_t index = 0; index < table.size(); ++index) {
    if (!pressed_[index]) continue;
    unsigned position = table[index].position;
    const unsigned half = table[index].half;
    unsigned bit = table[index].bit;
    if (altSwapped && half == FIRST_HALF) {
      if (position == ALT_POSITION && bit == ALT_BIT) {
        position = PAUSE_POSITION;
        bit = PAUSE_BIT;
      } else if (position == PAUSE_POSITION && bit == PAUSE_BIT) {
        position = ALT_POSITION;
        bit = ALT_BIT;
      } else if (layout_ == Layout::Extended && position == PAUSE_POSITION && bit == SECOND_SPACE_BIT) {
        continue;
      }
    }
    matrix_[position][half] = static_cast<std::uint8_t>(matrix_[position][half] | (1U << bit));
    /* Alt 也接在 End 位置的精简键盘：Alt 按下时 End 那一位也为按下。 */
    if (altAtEnd_ && layout_ == Layout::Reduced && position == ALT_POSITION && half == FIRST_HALF && bit == ALT_BIT) {
      matrix_[END_POSITION][FIRST_HALF] = static_cast<std::uint8_t>(matrix_[END_POSITION][FIRST_HALF] | (1U << END_BIT));
    }
  }
}

}  /* namespace ember::logic::hardware */
