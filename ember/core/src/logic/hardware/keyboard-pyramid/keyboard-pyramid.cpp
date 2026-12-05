/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-pyramid.cpp
 * 说明：逐列读出的矩阵键盘的实现：三种扫描写法与两张键位表。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/keyboard-pyramid/keyboard-pyramid.hpp"

#include <span>
#include <string_view>

namespace ember::logic::hardware {

namespace {

/* 金字塔写法写 $4016 的命令字。 */
constexpr std::uint8_t PYRAMID_FIRST_ROW_LOW = 0x00;
constexpr std::uint8_t PYRAMID_FIRST_ROW_HIGH = 0x01;
constexpr std::uint8_t PYRAMID_FIRST_COLUMN = 0x02;
constexpr std::uint8_t PYRAMID_NEXT_ROW_LOW = 0x06;
constexpr std::uint8_t PYRAMID_NEXT_ROW_HIGH = 0x07;

/* 泽诚写法写 $4016 的命令字。 */
constexpr std::uint8_t ZECHENG_FIRST_ROW_STEP_BY_SIX = 0x00;
constexpr std::uint8_t ZECHENG_FIRST_COLUMN = 0x02;
constexpr std::uint8_t ZECHENG_STEP = 0x03;
constexpr std::uint8_t ZECHENG_FIRST_ROW_STEP_BY_THREE = 0x05;
constexpr std::uint8_t ZECHENG_STEP_SIX = 0x06;
constexpr std::uint8_t ZECHENG_FIRST_COLUMN_ALT = 0x07;

/* 金旺写法写 $4016 的命令字。 */
constexpr std::uint8_t KINGWON_FIRST_COLUMN = 0x04;
constexpr std::uint8_t KINGWON_NEXT_ROW = 0x05;
constexpr std::uint8_t KINGWON_FIRST_ROW = 0x07;

/** 行号过了这一行回到第 0 行（三种写法相同）。 */
constexpr unsigned LAST_ROW = 12;
/** 泽诚写法读得到键的最后一行。 */
constexpr unsigned ZECHENG_LAST_KEY_ROW = 10;
/** 金旺写法读得到键的最后一行。 */
constexpr unsigned KINGWON_LAST_KEY_ROW = 9;
/** 金字塔写法的列计数器是 8 位的。 */
constexpr unsigned PYRAMID_COLUMN_COUNTER_MASK = 0xFF;

/** 一个键位：PC 的键位名（KeyboardEvent.code）与它在矩阵里的位置。 */
struct KeyPosition {
  const char* code;
  std::uint8_t row;
  std::uint8_t column;
};

/**
 * 金字塔写法的键位表。第 0 行是修饰键与空格、Esc（左右 Shift、
 * Ctrl、Alt 各占同一个位置），第 1 行是功能键，
 * 第 2 至 9 行是字母、数字与小键盘，第 10 行是 F9 至 F12 与小键盘减号，第 11 行是编辑与光标键，
 * 第 12 行是 Print Screen、Scroll Lock、Page Up、Home 与 Pause。
 */
constexpr KeyPosition PYRAMID_KEYS[] = {
    {"ShiftLeft", 0, 0}, {"ShiftRight", 0, 0}, {"Tab", 0, 1}, {"Backquote", 0, 2}, {"ControlLeft", 0, 3},
    {"ControlRight", 0, 3}, {"CapsLock", 0, 4}, {"AltLeft", 0, 5}, {"AltRight", 0, 5}, {"Space", 0, 6},
    {"Escape", 0, 7},
    {"F3", 1, 0}, {"F1", 1, 1}, {"F2", 1, 2}, {"F8", 1, 3}, {"F4", 1, 4}, {"F5", 1, 5}, {"F7", 1, 6}, {"F6", 1, 7},
    {"KeyZ", 2, 0}, {"KeyQ", 2, 1}, {"Digit1", 2, 2}, {"Enter", 2, 3}, {"KeyA", 2, 4}, {"NumpadDecimal", 2, 5},
    {"Numpad0", 2, 6}, {"NumpadAdd", 2, 7},
    {"KeyX", 3, 0}, {"KeyW", 3, 1}, {"Digit2", 3, 2}, {"Numpad9", 3, 3}, {"KeyS", 3, 4}, {"Numpad6", 3, 5},
    {"Numpad3", 3, 6}, {"NumpadMultiply", 3, 7},
    {"KeyC", 4, 0}, {"KeyE", 4, 1}, {"Digit3", 4, 2}, {"Numpad8", 4, 3}, {"KeyD", 4, 4}, {"Numpad5", 4, 5},
    {"Numpad2", 4, 6}, {"NumpadDivide", 4, 7},
    {"KeyV", 5, 0}, {"KeyR", 5, 1}, {"Digit4", 5, 2}, {"Numpad7", 5, 3}, {"KeyF", 5, 4}, {"Numpad4", 5, 5},
    {"Numpad1", 5, 6}, {"NumLock", 5, 7},
    {"KeyB", 6, 0}, {"KeyT", 6, 1}, {"Digit5", 6, 2}, {"BracketRight", 6, 3}, {"KeyG", 6, 4},
    {"NumpadEnter", 6, 5}, {"Backslash", 6, 6}, {"Backspace", 6, 7},
    {"Comma", 7, 0}, {"KeyI", 7, 1}, {"Digit8", 7, 2}, {"KeyO", 7, 3}, {"KeyK", 7, 4}, {"KeyL", 7, 5},
    {"Period", 7, 6}, {"Digit9", 7, 7},
    {"KeyM", 8, 0}, {"KeyU", 8, 1}, {"Digit7", 8, 2}, {"KeyP", 8, 3}, {"KeyJ", 8, 4}, {"Semicolon", 8, 5},
    {"Slash", 8, 6}, {"Digit0", 8, 7},
    {"KeyN", 9, 0}, {"KeyY", 9, 1}, {"Digit6", 9, 2}, {"BracketLeft", 9, 3}, {"KeyH", 9, 4}, {"Quote", 9, 5},
    {"Equal", 9, 6}, {"Minus", 9, 7},
    {"F9", 10, 2}, {"NumpadSubtract", 10, 3}, {"F10", 10, 5}, {"F11", 10, 6}, {"F12", 10, 7},
    {"Delete", 11, 0}, {"End", 11, 1}, {"Insert", 11, 2}, {"ArrowLeft", 11, 3}, {"PageDown", 11, 4},
    {"ArrowDown", 11, 5}, {"ArrowRight", 11, 6}, {"ArrowUp", 11, 7},
    {"PrintScreen", 12, 3}, {"ScrollLock", 12, 4}, {"PageUp", 12, 5}, {"Home", 12, 6}, {"Pause", 12, 7}};

/**
 * 泽诚与金旺写法的键位表：11 行 8 列，第 9、10 行是功能键与小键盘的运算键；
 * 这种键盘的小键盘数字与光标键、编辑键是同一组键（程序把它们当作数字或光标），
 * 所以小键盘数字与小数点接在光标键、编辑键的位置，和已有的 Numpad5 一样。
 */
constexpr KeyPosition ZECHENG_KEYS[] = {
    {"KeyZ", 0, 0}, {"KeyA", 0, 1}, {"KeyQ", 0, 2}, {"Digit1", 0, 3}, {"ShiftLeft", 0, 4}, {"ShiftRight", 0, 4},
    {"CapsLock", 0, 5}, {"Tab", 0, 6}, {"Backquote", 0, 7},
    {"KeyC", 1, 0}, {"KeyD", 1, 1}, {"KeyE", 1, 2}, {"Digit3", 1, 3}, {"KeyX", 1, 4}, {"KeyS", 1, 5},
    {"KeyW", 1, 6}, {"Digit2", 1, 7},
    {"KeyB", 2, 0}, {"KeyG", 2, 1}, {"KeyT", 2, 2}, {"Digit5", 2, 3}, {"KeyV", 2, 4}, {"KeyF", 2, 5},
    {"KeyR", 2, 6}, {"Digit4", 2, 7},
    {"KeyM", 3, 0}, {"KeyJ", 3, 1}, {"KeyU", 3, 2}, {"Digit7", 3, 3}, {"KeyN", 3, 4}, {"KeyH", 3, 5},
    {"KeyY", 3, 6}, {"Digit6", 3, 7},
    {"Period", 4, 0}, {"KeyL", 4, 1}, {"KeyO", 4, 2}, {"Digit9", 4, 3}, {"Comma", 4, 4}, {"KeyK", 4, 5},
    {"KeyI", 4, 6}, {"Digit8", 4, 7},
    {"Backslash", 5, 0}, {"Quote", 5, 1}, {"BracketLeft", 5, 2}, {"Minus", 5, 3}, {"Slash", 5, 4},
    {"Semicolon", 5, 5}, {"KeyP", 5, 6}, {"Digit0", 5, 7},
    {"End", 6, 0}, {"ArrowLeft", 6, 1}, {"Home", 6, 2}, {"Backspace", 6, 4}, {"Enter", 6, 5},
    {"BracketRight", 6, 6}, {"Equal", 6, 7},
    {"PageDown", 7, 0}, {"ArrowRight", 7, 1}, {"PageUp", 7, 2}, {"Escape", 7, 3}, {"ArrowDown", 7, 4},
    {"Numpad5", 7, 5}, {"ArrowUp", 7, 6},
    {"Delete", 8, 0}, {"NumpadEnter", 8, 3}, {"Insert", 8, 4}, {"Space", 8, 5}, {"AltLeft", 8, 6},
    {"AltRight", 8, 6}, {"ControlLeft", 8, 7}, {"ControlRight", 8, 7},
    {"F8", 9, 0}, {"F7", 9, 1}, {"F6", 9, 2}, {"F5", 9, 3}, {"F4", 9, 4}, {"F3", 9, 5}, {"F2", 9, 6},
    {"F1", 9, 7},
    {"NumpadAdd", 10, 0}, {"NumpadSubtract", 10, 1}, {"NumpadMultiply", 10, 2}, {"NumpadDivide", 10, 3},
    {"F12", 10, 4}, {"F11", 10, 5}, {"F10", 10, 6}, {"F9", 10, 7},
    {"Numpad1", 6, 0}, {"Numpad4", 6, 1}, {"Numpad7", 6, 2}, {"Numpad3", 7, 0}, {"Numpad6", 7, 1},
    {"Numpad9", 7, 2}, {"Numpad2", 7, 4}, {"Numpad8", 7, 6}, {"Numpad0", 8, 4}, {"NumpadDecimal", 8, 0}};

/** 扫描写法用的键位表。 */
std::span<const KeyPosition> keyTable(KeyboardPyramid::Protocol protocol) {
  if (protocol == KeyboardPyramid::Protocol::Pyramid) return PYRAMID_KEYS;
  return ZECHENG_KEYS;
}

/** 下一行的行号：过了最后一行回到第 0 行。 */
unsigned nextRow(unsigned row) { return row >= LAST_ROW ? 0 : row + 1; }

}  /* namespace */

/** 三种写法各按自己的命令字移动行与列，不认识的值不动。 */
void KeyboardPyramid::write(std::uint8_t value) {
  switch (protocol_) {
    case Protocol::Pyramid:
      if (value == PYRAMID_FIRST_ROW_LOW || value == PYRAMID_FIRST_ROW_HIGH) {
        row_ = 0;
      } else if (value == PYRAMID_FIRST_COLUMN) {
        column_ = 0;
      } else if (value == PYRAMID_NEXT_ROW_LOW || value == PYRAMID_NEXT_ROW_HIGH) {
        row_ = nextRow(row_);
      }
      return;
    case Protocol::Kingwon:
      if (value == KINGWON_FIRST_COLUMN) {
        column_ = 0;
      } else if (value == KINGWON_NEXT_ROW) {
        row_ = nextRow(row_);
      } else if (value == KINGWON_FIRST_ROW) {
        row_ = 0;
      }
      return;
    case Protocol::Zecheng:
      break;
  }
  switch (value) {
    case ZECHENG_FIRST_ROW_STEP_BY_SIX:
      stepBySix_ = true;
      row_ = 0;
      break;
    case ZECHENG_FIRST_COLUMN:
    case ZECHENG_FIRST_COLUMN_ALT:
      column_ = 0;
      break;
    case ZECHENG_STEP:
      if (stepBySix_) {
        column_ = 0;
      } else {
        row_ = nextRow(row_);
      }
      break;
    case ZECHENG_FIRST_ROW_STEP_BY_THREE:
      stepBySix_ = false;
      row_ = 0;
      break;
    case ZECHENG_STEP_SIX:
      if (stepBySix_) row_ = nextRow(row_);
      break;
    default:
      break;
  }
}

/** 读得到键的行才移动列：金字塔写法的列计数器是 8 位的，其他写法停在第 8 列之后。 */
std::uint8_t KeyboardPyramid::read() {
  const std::uint8_t value = peek();
  if (!rowReadable()) return value;
  if (protocol_ == Protocol::Pyramid) {
    column_ = (column_ + 1) & PYRAMID_COLUMN_COUNTER_MASK;
  } else if (column_ < COLUMNS) {
    ++column_;
  }
  return value;
}

std::uint8_t KeyboardPyramid::peek() const { return output(pressedAt(column_)); }

/** 按键位表找到所有对应的位置（左右 Shift 等对应同一个位置）。 */
bool KeyboardPyramid::setKey(std::string_view code, bool down) {
  bool found = false;
  for (const KeyPosition& position : keyTable(protocol_)) {
    if (code != position.code) continue;
    const auto mask = static_cast<std::uint8_t>(1U << position.column);
    std::uint8_t& row = rows_[position.row];
    row = down ? static_cast<std::uint8_t>(row | mask) : static_cast<std::uint8_t>(row & ~mask);
    found = true;
  }
  return found;
}

void KeyboardPyramid::reset() {
  row_ = 0;
  column_ = 0;
  stepBySix_ = false;
}

bool KeyboardPyramid::rowReadable() const {
  switch (protocol_) {
    case Protocol::Zecheng:
      return row_ <= ZECHENG_LAST_KEY_ROW;
    case Protocol::Kingwon:
      return row_ <= KINGWON_LAST_KEY_ROW;
    case Protocol::Pyramid:
      break;
  }
  return true;
}

bool KeyboardPyramid::pressedAt(unsigned column) const {
  if (!rowReadable() || column >= COLUMNS) return false;
  return ((rows_[row_] >> column) & 1U) != 0;
}

std::uint8_t KeyboardPyramid::output(bool pressed) const {
  const bool activeLow = protocol_ == Protocol::Kingwon;
  return pressed != activeLow ? DATA_MASK : 0;
}

}  /* namespace ember::logic::hardware */
