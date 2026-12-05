/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-xt.cpp
 * 说明：XT 键盘的实现：每帧同步与命令，见 keyboard-xt.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/keyboard-xt/keyboard-xt.hpp"

#include <optional>

#include "shared/keyboard/dik-scan-code.hpp"

namespace ember::logic::hardware {

namespace {

namespace kb = shared::keyboard;

/** 写 $4016 的命令。 */
constexpr std::uint8_t COMMAND_ASK_HIGH = 0x05;
constexpr std::uint8_t COMMAND_IDLE = 0x06;
constexpr std::uint8_t COMMAND_ASK_LOW = 0x07;

/** 扫描码里的松开标志。 */
constexpr std::uint8_t BREAK_FLAG = 0x80;
/** 读 $4016 时表示两个半字节都要过的位。 */
constexpr std::uint8_t BOTH_ASKED = 0x02;

/* 读 $4017 的半字节编码：取反、移位，位 4 带着半字节最高位的反相。 */
constexpr unsigned HIGH_NIBBLE = 0xF0;
constexpr unsigned LOW_NIBBLE = 0x0F;
constexpr unsigned HIGH_SHIFT = 3;
constexpr unsigned LOW_SHIFT = 1;
constexpr unsigned NIBBLE_WITH_FLAG = 0x1F;
constexpr unsigned NIBBLE_ONLY = 0x0F;
constexpr unsigned FLAG_BIT = 0x10;
/** 高半字节的最高位为 1（大于 $70）时不带标志位。 */
constexpr unsigned HIGH_TOP_SET = 0x70;
/** 低半字节的最高位为 1（大于 7）时不带标志位。 */
constexpr unsigned LOW_TOP_SET = 0x07;

}  /* namespace */

/** 命令与报告清空，按键保持。 */
void KeyboardXt::reset() {
  scan_ = 0;
  reporting_ = false;
  releasePending_ = false;
  releaseJustReported_ = false;
  highRequested_ = false;
  lowRequested_ = false;
  highAsked_ = false;
  lowAsked_ = false;
}

bool KeyboardXt::setKey(std::string_view code, bool down) {
  const std::optional<std::uint8_t> dik = kb::dikScanCode(code, kb::KeySet::Standard);
  if (!dik) return false;
  pressed_[*dik] = down;
  return true;
}

void KeyboardXt::releaseAll() { pressed_.fill(false); }

/** 有键按着就报扫描码最小的那个；全部松开后报一次最后那个键的松开码；报过松开码的下一帧不报。 */
void KeyboardXt::sync() {
  const bool skip = releaseJustReported_;
  releaseJustReported_ = false;
  int lowest = -1;
  for (unsigned dik = 0; dik < pressed_.size(); ++dik) {
    if (!pressed_[dik]) continue;
    const auto scan = static_cast<int>(dik & kb::SCAN_CODE_MASK);
    if (lowest < 0 || scan < lowest) lowest = scan;
  }
  if (lowest >= 0) {
    scan_ = static_cast<std::uint8_t>(lowest);
    releasePending_ = true;
    reporting_ = !skip;
  } else if (releasePending_) {
    scan_ = static_cast<std::uint8_t>(scan_ | BREAK_FLAG);
    releasePending_ = false;
    releaseJustReported_ = true;
    reporting_ = !skip;
  } else {
    reporting_ = false;
  }
}

/** 只认 $05、$06、$07，其他值（程序在读手柄时也会写）忽略。 */
void KeyboardXt::write(std::uint8_t value) {
  switch (value) {
    case COMMAND_ASK_HIGH:
      highRequested_ = true;
      lowRequested_ = false;
      highAsked_ = true;
      break;
    case COMMAND_IDLE:
      highRequested_ = false;
      lowRequested_ = false;
      highAsked_ = false;
      lowAsked_ = false;
      break;
    case COMMAND_ASK_LOW:
      highRequested_ = false;
      lowRequested_ = true;
      lowAsked_ = true;
      break;
    default:
      break;
  }
}

std::uint8_t KeyboardXt::read4016() const { return highAsked_ && lowAsked_ ? BOTH_ASKED : 0x00; }

std::uint8_t KeyboardXt::read4017() const {
  if (!reporting_) return 0;
  if (highRequested_) {
    const unsigned high = scan_ & HIGH_NIBBLE;
    return static_cast<std::uint8_t>(((high ^ 0xFFU) >> HIGH_SHIFT) & (high > HIGH_TOP_SET ? NIBBLE_ONLY : NIBBLE_WITH_FLAG));
  }
  if (lowRequested_) {
    const unsigned low = scan_ & LOW_NIBBLE;
    return static_cast<std::uint8_t>((((low ^ 0xFFU) << LOW_SHIFT) & NIBBLE_ONLY) | (low > LOW_TOP_SET ? 0U : FLAG_BIT));
  }
  return 0;
}

}  /* namespace ember::logic::hardware */
