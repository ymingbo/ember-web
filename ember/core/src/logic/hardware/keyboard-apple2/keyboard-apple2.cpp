/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-apple2.cpp
 * 说明：苹果 II 类机器键盘的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/keyboard-apple2/keyboard-apple2.hpp"

#include <algorithm>
#include <array>

namespace ember::logic::hardware {

namespace {

/** 一个键位：不按 Shift 与按 Shift 的 ASCII 码。 */
struct KeyEntry {
  std::string_view code;
  std::uint8_t plain;
  std::uint8_t shifted;
};

constexpr std::array<KeyEntry, 32> SYMBOL_KEYS{{
    {"Digit1", '1', '!'},        {"Digit2", '2', '@'},     {"Digit3", '3', '#'},      {"Digit4", '4', '$'},     {"Digit5", '5', '%'},         {"Digit6", '6', '^'},
    {"Digit7", '7', '&'},        {"Digit8", '8', '*'},     {"Digit9", '9', '('},      {"Digit0", '0', ')'},     {"Minus", '-', '_'},          {"Equal", '=', '+'},
    {"BracketLeft", '[', '{'},   {"BracketRight", ']', '}'}, {"Backslash", '\\', '|'}, {"Semicolon", ';', ':'}, {"Quote", '\'', '"'},         {"Comma", ',', '<'},
    {"Period", '.', '>'},        {"Slash", '/', '?'},      {"Backquote", '`', '~'},   {"Space", ' ', ' '},      {"Enter", 0x0D, 0x0D},        {"NumpadEnter", 0x0D, 0x0D},
    {"Escape", 0x1B, 0x1B},      {"Tab", 0x09, 0x09},      {"Backspace", 0x08, 0x08}, {"Delete", 0x7F, 0x7F},   {"ArrowLeft", 0x08, 0x08},    {"ArrowRight", 0x15, 0x15},
    {"ArrowUp", 0x0B, 0x0B},     {"ArrowDown", 0x0A, 0x0A},
}};

/** 是 KeyA 到 KeyZ 就返回字母下标（0 到 25），否则 -1。 */
int letterIndex(std::string_view code) {
  if (code.size() == 4 && code.substr(0, 3) == "Key" && code[3] >= 'A' && code[3] <= 'Z') return code[3] - 'A';
  return -1;
}

/** 功能键：键码固定，不随 Shift 与 Ctrl 变化。 */
struct FunctionKey {
  std::string_view code;
  std::uint8_t value;
};

constexpr std::array<FunctionKey, 9> FUNCTION_KEYS{{
    {"F1", 0x01},  // 字母输入方式
    {"F2", 0x0C},  // 拼音输入方式
    {"F3", 0x17},  // 区位输入方式
    {"F4", 0x14},  // 用户扩充输入方式
    {"F5", 0x06},  // 用户扩充输入方式
    {"F6", 0x1F},  // 中文
    {"F7", 0x11},  // 西文
    {"F8", 0x16},  // 自检（TEST）
    {"Pause", 0x03},  // 退出（QUIT）
}};

const FunctionKey* findFunction(std::string_view code) {
  const auto found = std::find_if(FUNCTION_KEYS.begin(), FUNCTION_KEYS.end(), [code](const FunctionKey& entry) { return entry.code == code; });
  return found == FUNCTION_KEYS.end() ? nullptr : &*found;
}

const KeyEntry* findSymbol(std::string_view code) {
  const auto found = std::find_if(SYMBOL_KEYS.begin(), SYMBOL_KEYS.end(), [code](const KeyEntry& entry) { return entry.code == code; });
  return found == SYMBOL_KEYS.end() ? nullptr : &*found;
}

/** 重复事件的标记：起始延迟到期，与每次重复的时刻。 */
constexpr std::uint32_t TAG_DELAY_ELAPSED = 0;
constexpr std::uint32_t TAG_REPEAT = 1;

}  // namespace

void KeyboardApple2::attachRepeatTimer(contracts::hardware::Scheduler& scheduler, contracts::hardware::MasterTime frameTicks) {
  scheduler_ = &scheduler;
  frameTicks_ = frameTicks;
}

void KeyboardApple2::restartRepeat() {
  stopRepeat();
  // 1/4 秒周期的边沿随视频计数自由运行：按下后的第一个边沿开始计，到第 3 个边沿重复开始
  const contracts::hardware::MasterTime quarter = frameTicks_ * QUARTER_SECOND_FRAMES;
  pending_ = scheduler_->scheduleAt((scheduler_->now() / quarter + REPEAT_DELAY_EDGES) * quarter, *this, TAG_DELAY_ELAPSED);
}

void KeyboardApple2::stopRepeat() {
  if (pending_ == contracts::hardware::NO_EVENT) return;
  scheduler_->cancel(pending_);
  pending_ = contracts::hardware::NO_EVENT;
}

void KeyboardApple2::onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) {
  pending_ = contracts::hardware::NO_EVENT;
  if (down_.empty()) return;
  // 起始延迟到期时只是进入重复状态，第一次重新锁存在下一个重复边沿
  if (tag == TAG_REPEAT) strobe_ = true;
  const contracts::hardware::MasterTime interval = frameTicks_ * REPEAT_INTERVAL_FRAMES;
  pending_ = scheduler_->scheduleAt((when / interval + 1) * interval, *this, TAG_REPEAT);
}

int KeyboardApple2::asciiFor(std::string_view code) const {
  const bool control = controlLeft_ || controlRight_;
  const bool appleII = model_ == Apple2KeyboardModel::AppleII;
  if (model_ == Apple2KeyboardModel::CecI) {
    if (const FunctionKey* function = findFunction(code)) return function->value;
  }
  // 苹果 IIe 的 Delete 键在 PC 键盘的 Backspace 位置。
  if (model_ == Apple2KeyboardModel::AppleIIe && code == "Backspace") return 0x7F;
  const int letter = letterIndex(code);
  if (letter >= 0) {
    if (control) return letter + 1;
    // 苹果 II/II+ 没有小写字形，字母总是大写。
    const bool upper = appleII || capsLock_ || shiftDown();
    return (upper ? 'A' : 'a') + letter;
  }
  const KeyEntry* entry = findSymbol(code);
  if (entry == nullptr) return -1;
  int value = shiftDown() ? entry->shifted : entry->plain;
  if (control) {
    if (appleII) {
      // 键盘编码器把 Ctrl 组合的字符码高两位清掉。
      return value & 0x1F;
    }
    // 数字 6 与 Ctrl 产生 $1E；括号、反斜线与（Shift 的）减号产生 $1B-$1D、$1F；
    // 其余数字与符号不变。
    if (code == "Digit6") return 0x1E;
    if (value == '[' || value == '\\' || value == ']' || value == '_') value &= 0x1F;
  }
  return value;
}

bool KeyboardApple2::setKey(std::string_view code, bool down) {
  if (code == "ShiftLeft") {
    shiftLeft_ = down;
    return true;
  }
  if (code == "ShiftRight") {
    shiftRight_ = down;
    return true;
  }
  if (code == "ControlLeft") {
    controlLeft_ = down;
    return true;
  }
  if (code == "ControlRight") {
    controlRight_ = down;
    return true;
  }
  if (code == "AltLeft") {
    openApple_ = down;
    return true;
  }
  if (code == "AltRight") {
    solidApple_ = down;
    return true;
  }
  if (code == "CapsLock") {
    // 苹果 II/II+ 没有大小写锁定键。
    if (model_ == Apple2KeyboardModel::AppleII) return false;
    if (down) capsLock_ = !capsLock_;
    return true;
  }
  const int value = asciiFor(code);
  if (value < 0) return false;
  const auto position = std::find(down_.begin(), down_.end(), code);
  if (!down) {
    if (position != down_.end()) down_.erase(position);
    if (down_.empty() && scheduler_ != nullptr) stopRepeat();
    return true;
  }
  // 接了调度器的键盘自己重复，输入事件的重复不再重新锁存
  if (position != down_.end() && scheduler_ != nullptr) return true;
  if (position == down_.end()) down_.emplace_back(code);
  latch_ = static_cast<std::uint8_t>(value & 0x7F);
  strobe_ = true;
  if (scheduler_ != nullptr) restartRepeat();
  return true;
}

bool KeyboardApple2::westernKeyDown() const { return std::find(down_.begin(), down_.end(), "F7") != down_.end(); }

void KeyboardApple2::releaseAll() {
  down_.clear();
  if (scheduler_ != nullptr) stopRepeat();
  shiftLeft_ = false;
  shiftRight_ = false;
  controlLeft_ = false;
  controlRight_ = false;
  openApple_ = false;
  solidApple_ = false;
}

void KeyboardApple2::powerOn() {
  // 时钟归零时旧事件已被丢弃，旧编号不能再用来取消
  pending_ = contracts::hardware::NO_EVENT;
  releaseAll();
  latch_ = 0;
  strobe_ = false;
  capsLock_ = true;
}

}  // namespace ember::logic::hardware
