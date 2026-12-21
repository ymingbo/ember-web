// ---------------------------------------------------------------------------
// 键盘键码映射实测（直接测 KeyboardYuxing 这个矩阵类，最干净的入口）
//
// selectLow / selectHigh / read / setKey 都是 public 的，不需要绕过访问控制。
// 目的：把排查范围一刀切清 ——
//   若这里全部命中，说明键码映射与核心矩阵完全正常，问题一定在 Kotlin/JNI 侧；
//   若有未命中，说明我给的 code 字符串与键位表不符。
// ---------------------------------------------------------------------------

#include <cstdio>
#include <cstdint>
#include <string_view>

#include "logic/hardware/keyboard-yuxing/keyboard-yuxing.hpp"

using ember::logic::hardware::KeyboardYuxing;

namespace {

/** 选中某一行后读（位 n = 列 n，按下为 1）。 */
std::uint8_t readRow(KeyboardYuxing& kb, int row) {
  kb.selectLow(0);
  kb.selectHigh(0);
  if (row < 8) {
    kb.selectLow(static_cast<std::uint8_t>(1U << row));
  } else {
    kb.selectHigh(static_cast<std::uint8_t>(1U << (row - 8)));
  }
  return kb.read();
}

/**
 * 全量扫描：按下某个键，看矩阵里哪个 (行, 列) 被点亮。
 * 返回 -1 表示键位表里没有这个键（setKey 返回 false）。
 */
int scan(KeyboardYuxing& kb, std::string_view code, int* outRow, int* outCol) {
  if (!kb.setKey(code, true)) {
    kb.releaseAll();
    return -1;
  }
  *outRow = *outCol = -1;
  for (int row = 0; row < static_cast<int>(KeyboardYuxing::ROWS); ++row) {
    const std::uint8_t bits = readRow(kb, row);
    if (bits == 0) continue;
    for (int col = 0; col < static_cast<int>(KeyboardYuxing::COLUMNS); ++col) {
      if (bits & (1U << col)) {
        *outRow = row;
        *outCol = col;
      }
    }
  }
  kb.releaseAll();
  return 0;
}

}  // namespace

int main() {
  KeyboardYuxing kb;

  // 安卓 sendCharacter 会产出的全部键码 + 常用功能键。
  const char* codes[] = {
      // 字母（安卓 codeOfChar 生成 KeyA..KeyZ）
      "KeyA", "KeyB", "KeyC", "KeyD", "KeyE", "KeyF", "KeyG", "KeyH",
      "KeyI", "KeyJ", "KeyK", "KeyL", "KeyM", "KeyN", "KeyO", "KeyP",
      "KeyQ", "KeyR", "KeyS", "KeyT", "KeyU", "KeyV", "KeyW", "KeyX",
      "KeyY", "KeyZ",
      // 数字
      "Digit0", "Digit1", "Digit2", "Digit3", "Digit4",
      "Digit5", "Digit6", "Digit7", "Digit8", "Digit9",
      // 常用
      "-", "=", "[", "]", "\\", ";", "'", ",", ".", "/", "`",
  };

  std::printf("=== 键码 → 矩阵位置（键位表 keyTable 实测）===\n");
  int ok = 0, missing = 0;
  for (const char* code : codes) {
    int row = -1, col = -1;
    const int r = scan(kb, code, &row, &col);
    if (r < 0) {
      std::printf("  %-10s ❌ 键位表里没有\n", code);
      ++missing;
    } else {
      std::printf("  %-10s → 行%-2d 列%-2d ✅\n", code, row, col);
      ++ok;
    }
  }
  std::printf("\n命中 %d，缺失 %d\n", ok, missing);

  std::printf("\n=== 我给的标点 code 是否正确 ===\n");
  const char* punct[] = {"Minus", "Equal", "BracketLeft", "BracketRight",
                         "Backslash", "Semicolon", "Quote", "Comma",
                         "Period", "Slash", "Backquote", "Space", "Enter",
                         "Escape", "ArrowUp", "ArrowDown", "ArrowLeft",
                         "ArrowRight", "Backspace", "Tab", "ShiftLeft",
                         "ControlLeft", "AltLeft"};
  for (const char* code : punct) {
    int row = -1, col = -1;
    const int r = scan(kb, code, &row, &col);
    if (r < 0) {
      std::printf("  %-14s ❌ 键位表里没有\n", code);
    } else {
      std::printf("  %-14s → 行%-2d 列%-2d ✅\n", code, row, col);
    }
  }

  return 0;
}
