/*
 * ------------------------------------------------------------------------
 * 名称：text-typist.cpp
 * 说明：文字输入器的实现，见 text-typist.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * ------------------------------------------------------------------------
 */

#include "logic/input/text-typist.hpp"

#include <string_view>
#include <utility>

#include "contracts/hardware/input-event.hpp"

namespace ember::logic::input {

namespace hw = contracts::hardware;

namespace {

constexpr const char* kShiftCode = "ShiftLeft";

/** 用户按着这些键时机器收到的是组合键，输入要等他松开。 */
constexpr const char* kModifierCodes[] = {"ControlLeft", "ControlRight", "AltLeft", "AltRight", "ShiftLeft", "ShiftRight"};

/** 敲一个字符的某一步：按下或松开哪个键，以及之后等几帧。 */
struct Step {
  std::string_view code;
  bool down;
  int wait;
};

/** 带 Shift 的字符分四步（按 Shift、按键、松键、松 Shift），否则两步。 */
std::size_t stepCount(const TypedKey& key) { return key.shift ? 4 : 2; }

Step stepAt(const TypedKey& key, std::size_t phase) {
  if (!key.shift) {
    return phase == 0 ? Step{key.code, true, TextTypist::KEY_HOLD_FRAMES} : Step{key.code, false, TextTypist::KEY_RELEASE_FRAMES};
  }
  switch (phase) {
    case 0: return {kShiftCode, true, TextTypist::SHIFT_LEAD_FRAMES};
    case 1: return {key.code, true, TextTypist::KEY_HOLD_FRAMES};
    case 2: return {key.code, false, TextTypist::SHIFT_LEAD_FRAMES};
    default: return {kShiftCode, false, TextTypist::KEY_RELEASE_FRAMES};
  }
}

bool modifierHeld(const std::set<std::string>& heldKeys) {
  for (const char* code : kModifierCodes) {
    if (heldKeys.count(code) != 0) return true;
  }
  return false;
}

}  // namespace

TextTypist::TextTypist(FinishHandler onFinished) : onFinished_(std::move(onFinished)) {}

void TextTypist::start(TypingPlan plan) {
  plan_ = std::move(plan);
  index_ = 0;
  phase_ = 0;
  typed_ = 0;
  waitFrames_ = 0;
  pressedKey_.clear();
  shiftPressed_ = false;
  active_ = true;
  if (plan_.keys.empty()) finish(false);
}

void TextTypist::abort(hw::Machine& machine) {
  if (!active_) return;
  if (!pressedKey_.empty()) machine.input(hw::KeyInput{pressedKey_, false});
  if (shiftPressed_) machine.input(hw::KeyInput{kShiftCode, false});
  finish(true);
}

void TextTypist::discard() {
  if (active_) finish(true);
}

void TextTypist::frameCompleted(hw::Machine& machine, const std::set<std::string>& heldKeys) {
  if (!active_) return;
  if (!machine.isPoweredOn()) {
    finish(true);
    return;
  }
  if (waitFrames_ > 0 && --waitFrames_ > 0) return;
  // 新字符开始之前，用户还按着 Ctrl、Alt、Shift 就再等一帧
  if (phase_ == 0 && modifierHeld(heldKeys)) return;
  const TypedKey& key = plan_.keys[index_];
  const Step step = stepAt(key, phase_);
  machine.input(hw::KeyInput{std::string(step.code), step.down});
  if (step.code == kShiftCode) shiftPressed_ = step.down;
  else pressedKey_ = step.down ? key.code : std::string();
  waitFrames_ = step.wait;
  if (++phase_ < stepCount(key)) return;
  phase_ = 0;
  ++typed_;
  if (++index_ == plan_.keys.size()) finish(false);
}

void TextTypist::finish(bool aborted) {
  const TypingReport report{typed_, plan_.skipped, aborted};
  active_ = false;
  plan_ = TypingPlan{};
  pressedKey_.clear();
  shiftPressed_ = false;
  if (onFinished_) onFinished_(report);
}

}  // namespace ember::logic::input
