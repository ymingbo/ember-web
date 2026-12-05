/*
 * ------------------------------------------------------------------------
 * 名称：dik-scan-code.hpp
 * 说明：物理键位（KeyboardEvent.code）到 PC 键盘第一套扫描码的对照：各种 PC 式键盘共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：取值的写法同 DirectInput 的键码：普通键是第一套扫描码，
 *       带扩展前缀（$E0）的键是扫描码的低 7 位加 $80；
 *       低 7 位就是它与原键共用的扫描码（如上方向键 $C8 的低 7 位是小键盘 8 的 $48）；
 *       PrintScreen、Pause、两个 Windows 键与菜单键发的是特别的序列，只在完整的键集里。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace ember::shared::keyboard {

/** 带扩展前缀的键在键码里的标志位。 */
inline constexpr std::uint8_t EXTENDED_FLAG = 0x80;
/** 键码里扫描码的位。 */
inline constexpr std::uint8_t SCAN_CODE_MASK = 0x7F;

/** 键集：标准的 101 键，或再加上发特别序列的 PrintScreen、Pause、Windows 键与菜单键。 */
enum class KeySet : std::uint8_t { Standard, Full };

/** 一个键：物理键位名与键码。 */
struct DikKey {
  std::string_view code;
  std::uint8_t dik;
  /** 只在完整的键集里。 */
  bool special;
};

/** 对照表。 */
inline constexpr DikKey DIK_KEYS[] = {
    {"Escape", 0x01, false}, {"Digit1", 0x02, false}, {"Digit2", 0x03, false}, {"Digit3", 0x04, false},
    {"Digit4", 0x05, false}, {"Digit5", 0x06, false}, {"Digit6", 0x07, false}, {"Digit7", 0x08, false},
    {"Digit8", 0x09, false}, {"Digit9", 0x0A, false}, {"Digit0", 0x0B, false}, {"Minus", 0x0C, false},
    {"Equal", 0x0D, false}, {"Backspace", 0x0E, false}, {"Tab", 0x0F, false}, {"KeyQ", 0x10, false},
    {"KeyW", 0x11, false}, {"KeyE", 0x12, false}, {"KeyR", 0x13, false}, {"KeyT", 0x14, false},
    {"KeyY", 0x15, false}, {"KeyU", 0x16, false}, {"KeyI", 0x17, false}, {"KeyO", 0x18, false},
    {"KeyP", 0x19, false}, {"BracketLeft", 0x1A, false}, {"BracketRight", 0x1B, false}, {"Enter", 0x1C, false},
    {"ControlLeft", 0x1D, false}, {"KeyA", 0x1E, false}, {"KeyS", 0x1F, false}, {"KeyD", 0x20, false},
    {"KeyF", 0x21, false}, {"KeyG", 0x22, false}, {"KeyH", 0x23, false}, {"KeyJ", 0x24, false},
    {"KeyK", 0x25, false}, {"KeyL", 0x26, false}, {"Semicolon", 0x27, false}, {"Quote", 0x28, false},
    {"Backquote", 0x29, false}, {"ShiftLeft", 0x2A, false}, {"Backslash", 0x2B, false}, {"KeyZ", 0x2C, false},
    {"KeyX", 0x2D, false}, {"KeyC", 0x2E, false}, {"KeyV", 0x2F, false}, {"KeyB", 0x30, false},
    {"KeyN", 0x31, false}, {"KeyM", 0x32, false}, {"Comma", 0x33, false}, {"Period", 0x34, false},
    {"Slash", 0x35, false}, {"ShiftRight", 0x36, false}, {"NumpadMultiply", 0x37, false}, {"AltLeft", 0x38, false},
    {"Space", 0x39, false}, {"CapsLock", 0x3A, false}, {"F1", 0x3B, false}, {"F2", 0x3C, false},
    {"F3", 0x3D, false}, {"F4", 0x3E, false}, {"F5", 0x3F, false}, {"F6", 0x40, false},
    {"F7", 0x41, false}, {"F8", 0x42, false}, {"F9", 0x43, false}, {"F10", 0x44, false},
    {"NumLock", 0x45, false}, {"ScrollLock", 0x46, false}, {"Numpad7", 0x47, false}, {"Numpad8", 0x48, false},
    {"Numpad9", 0x49, false}, {"NumpadSubtract", 0x4A, false}, {"Numpad4", 0x4B, false}, {"Numpad5", 0x4C, false},
    {"Numpad6", 0x4D, false}, {"NumpadAdd", 0x4E, false}, {"Numpad1", 0x4F, false}, {"Numpad2", 0x50, false},
    {"Numpad3", 0x51, false}, {"Numpad0", 0x52, false}, {"NumpadDecimal", 0x53, false}, {"F11", 0x57, false},
    {"F12", 0x58, false},
    {"NumpadEnter", 0x9C, false}, {"ControlRight", 0x9D, false}, {"NumpadDivide", 0xB5, false},
    {"AltRight", 0xB8, false}, {"Home", 0xC7, false}, {"ArrowUp", 0xC8, false}, {"PageUp", 0xC9, false},
    {"ArrowLeft", 0xCB, false}, {"ArrowRight", 0xCD, false}, {"End", 0xCF, false}, {"ArrowDown", 0xD0, false},
    {"PageDown", 0xD1, false}, {"Insert", 0xD2, false}, {"Delete", 0xD3, false},
    {"PrintScreen", 0xB7, true}, {"Pause", 0xC5, true}, {"MetaLeft", 0xDB, true}, {"MetaRight", 0xDC, true},
    {"ContextMenu", 0xDD, true}};

/**
 * 物理键位的键码。
 *
 * @param code 物理键位，取 KeyboardEvent.code。
 * @param set 键集。
 * @return 键码；键集里没有这个键时返回空。
 */
constexpr std::optional<std::uint8_t> dikScanCode(std::string_view code, KeySet set) {
  for (const DikKey& key : DIK_KEYS) {
    if (key.code != code) continue;
    if (key.special && set == KeySet::Standard) return std::nullopt;
    return key.dik;
  }
  return std::nullopt;
}

}  /* namespace ember::shared::keyboard */
