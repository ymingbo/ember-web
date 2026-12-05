/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-bung.cpp
 * 说明：邦谷 AT 键盘接口的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/keyboard-bung/keyboard-bung.hpp"

#include <algorithm>
#include <optional>

#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/keyboard/dik-scan-code.hpp"
#include "shared/ps2/ps2-protocol.hpp"

namespace ember::logic::hardware {

namespace {

namespace hw = contracts::hardware;
namespace ps2 = shared::ps2;

constexpr std::uint8_t ECHO = 0xEE;
constexpr std::uint8_t CMD_ECHO = 0xEE;
constexpr std::uint8_t CMD_TYPEMATIC = 0xF3;
constexpr std::uint8_t RELEASE_PREFIX = 0xF0;
/** 状态寄存器：位 7、6 恒为 1，位 1、0 是键盘驱动的两根线，位 5-2 是控制寄存器上次写入的值。 */
constexpr std::uint8_t STATUS_ALWAYS_SET = 0xC0;
constexpr std::uint8_t STATUS_CONTROL_MASK = 0x3C;
constexpr std::uint8_t STATUS_CLOCK = 0x02;
constexpr std::uint8_t STATUS_DATA = 0x01;
/** 不重复的修饰键（码集 1，扩展键加 $80）：左右 Shift、左右 Ctrl、左右 Alt。 */
constexpr std::uint8_t KEY_LEFT_SHIFT = 0x2A;
constexpr std::uint8_t KEY_RIGHT_SHIFT = 0x36;
constexpr std::uint8_t KEY_LEFT_CONTROL = 0x1D;
constexpr std::uint8_t KEY_RIGHT_CONTROL = 0x9D;
constexpr std::uint8_t KEY_LEFT_ALT = 0x38;
constexpr std::uint8_t KEY_RIGHT_ALT = 0xB8;

/** 码集 1 的按下码（扩展键取低 7 位，借用小键盘的码）到码集 2 的按下码。 */
constexpr std::array<std::uint8_t, 128> SET1_TO_SET2 = {
    0x00, 0x76, 0x16, 0x1E, 0x26, 0x25, 0x2E, 0x36, 0x3D, 0x3E, 0x46, 0x45, 0x4E, 0x55, 0x66, 0x0D, 0x15, 0x1D, 0x24, 0x2D, 0x2C, 0x35, 0x3C, 0x43, 0x44, 0x4D, 0x54, 0x5B, 0x5A, 0x14, 0x1C, 0x1B,
    0x23, 0x2B, 0x34, 0x33, 0x3B, 0x42, 0x4B, 0x4C, 0x52, 0x0E, 0x12, 0x5D, 0x1A, 0x22, 0x21, 0x2A, 0x32, 0x31, 0x3A, 0x41, 0x49, 0x4A, 0x59, 0x7C, 0x11, 0x29, 0x58, 0x05, 0x06, 0x04, 0x0C, 0x03,
    0x0B, 0x83, 0x0A, 0x01, 0x09, 0x77, 0x7E, 0x6C, 0x75, 0x7D, 0x7B, 0x6B, 0x73, 0x74, 0x79, 0x69, 0x72, 0x7A, 0x70, 0x71, 0x00, 0x00, 0x00, 0x78, 0x07, 0x00, 0x00, 0x1F, 0x27, 0x2F, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

/** 修饰键按住时不重复。 */
bool repeats(std::uint8_t keyCode) {
  return keyCode != KEY_LEFT_SHIFT && keyCode != KEY_RIGHT_SHIFT && keyCode != KEY_LEFT_CONTROL && keyCode != KEY_RIGHT_CONTROL && keyCode != KEY_LEFT_ALT && keyCode != KEY_RIGHT_ALT;
}

}  /* namespace */

KeyboardBung::KeyboardBung(hw::Scheduler& scheduler, hw::MasterTime cpuCycleTicks, unsigned halfPeriodCycles) : scheduler_(scheduler), halfTicks_(static_cast<hw::MasterTime>(halfPeriodCycles) * cpuCycleTicks) {
  if (cpuCycleTicks < 1 || halfPeriodCycles < 1) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "CPU 周期的主时钟周期数与键盘时钟的半周期都必须大于 0");
  reset(true);
}

std::optional<std::uint8_t> KeyboardBung::scanCodeFor(std::string_view code) {
  return shared::keyboard::dikScanCode(code, shared::keyboard::KeySet::Full);
}

void KeyboardBung::setKey(std::uint8_t scanCode, bool down) { down_[scanCode] = down; }

void KeyboardBung::reset(bool power) {
  if (halfEvent_ != hw::NO_EVENT) scheduler_.cancel(halfEvent_);
  halfEvent_ = hw::NO_EVENT;
  control_ = 0x03;
  clock_ = false;
  data_ = true;
  state_ = STATE_IDLE;
  latch_ = 0;
  frame_ = 0;
  /* 刚复位时两根线都是高电平，时钟线在下一个半周期之后才读到高。 */
  lastToggle_ = scheduler_.now() - halfTicks_;
  sendQueue_.clear();
  receiveQueue_.clear();
  setRequest(false);
  if (power) down_.fill(false);
  current_.fill(false);
  previous_.fill(false);
  holdTime_.fill(0);
  arm();
}

void KeyboardBung::setRequest(bool raise) {
  if (raise_ == raise) return;
  raise_ = raise;
  if (requestChanged) requestChanged(raise_);
}

void KeyboardBung::push(std::uint8_t value) {
  if (sendQueue_.size() < QUEUE_CAPACITY) sendQueue_.push_back(value);
}

void KeyboardBung::writeControl(std::uint8_t value) {
  const bool wasReleased = (control_ & 2U) != 0;
  control_ = value;
  if ((value & 2U) == 0) {
    /* 主机把时钟线拉低：状态里读到低电平。 */
    clock_ = false;
  } else if (!wasReleased) {
    /* 放开之后线靠上拉升回高电平，要等半个周期。 */
    lastToggle_ = scheduler_.now();
  }
  settle();
}

std::uint8_t KeyboardBung::readStatus() {
  setRequest(false);
  return status();
}

std::uint8_t KeyboardBung::status() const {
  return static_cast<std::uint8_t>((control_ & STATUS_CONTROL_MASK) | STATUS_ALWAYS_SET | (clock_ ? STATUS_CLOCK : 0) | (data_ ? STATUS_DATA : 0));
}

void KeyboardBung::clearRequest() { setRequest(false); }

/* ---------------------------------------------------------------- 状态机 */

void KeyboardBung::beginTransfer(std::uint8_t state) {
  /* 时钟拉低，随即翻转一次：这一次翻转算作起始位之前的上升沿。 */
  state_ = state;
  clock_ = false;
  toggleClock();
}

void KeyboardBung::settle() {
  /* 一次检查最多让状态走一步；控制寄存器与队列不变时，几步之内必然稳定。 */
  for (unsigned pass = 0; pass < 4; ++pass) {
    const std::uint8_t before = state_;
    if (requestToSend()) state_ = STATE_IDLE;
    bool begun = false;
    if (state_ == STATE_IDLE) {
      if (requestToSend()) state_ = STATE_RECEIVE_REQUEST;
      if (released() && !sendQueue_.empty()) {
        beginTransfer(STATE_SEND_START);
        begun = true;
      }
    } else if (state_ == STATE_RECEIVE_REQUEST) {
      if ((control_ & 1U) == 0 && (control_ & 2U) != 0) {
        beginTransfer(STATE_RECEIVE_START);
        begun = true;
      }
      if (!begun && released() && !sendQueue_.empty()) {
        beginTransfer(STATE_SEND_START);
        begun = true;
      }
    }
    if (!begun && state_ == before) break;
  }
  processHostCommands();
  arm();
}

void KeyboardBung::toggleClock() {
  clock_ = !clock_;
  lastToggle_ = scheduler_.now();
  if (clock_) handleRisingEdge();
  else handleFallingEdge();
}

/** 主机发来的一帧在上升沿采样；停止位采完后解出字节，帧不对就放弃。 */
void KeyboardBung::handleRisingEdge() {
  const unsigned bit = control_ & 1U;
  if (state_ >= STATE_RECEIVE_START && state_ <= STATE_RECEIVE_STOP) {
    const unsigned index = state_ - STATE_RECEIVE_START;
    if (index == ps2::START_BIT) frame_ = 0;
    frame_ = static_cast<std::uint16_t>(frame_ | (bit << index));
    if (index == ps2::START_BIT && bit != 0) {
      state_ = STATE_IDLE;
    } else if (state_ == STATE_RECEIVE_STOP) {
      const std::optional<std::uint8_t> received = ps2::decodeFrame(frame_);
      if (!received) {
        state_ = STATE_IDLE;
      } else {
        receiveQueue_.push_back(*received);
        ++state_;
      }
    } else {
      ++state_;
    }
  } else if (state_ == STATE_RECEIVE_ACK) {
    /* 主机放开之后，键盘把数据线拉低作为应答。 */
    data_ = false;
    state_ = sendQueue_.empty() ? STATE_IDLE : STATE_SEND_START;
  }
}

/** 发给主机的一帧在下降沿改变数据线；起始位时从队列取出下一个字节。 */
void KeyboardBung::handleFallingEdge() {
  if (state_ < STATE_SEND_START || state_ > STATE_SEND_STOP) return;
  const unsigned index = state_ - STATE_SEND_START;
  if (index == ps2::START_BIT) {
    latch_ = sendQueue_.front();
    sendQueue_.pop_front();
  }
  data_ = ps2::frameBit(latch_, index);
  if (state_ == STATE_SEND_STOP) {
    state_ = sendQueue_.empty() ? STATE_IDLE : STATE_SEND_START;
  } else {
    ++state_;
  }
}

void KeyboardBung::processHostCommands() {
  while (!receiveQueue_.empty()) {
    switch (receiveQueue_.front()) {
      case ps2::COMMAND_RESET:
        receiveQueue_.pop_front();
        sendQueue_.clear();
        push(ps2::ACKNOWLEDGE);
        push(ps2::SELF_TEST_PASSED);
        break;
      case CMD_ECHO:
        receiveQueue_.pop_front();
        push(ECHO);
        break;
      case CMD_TYPEMATIC:
        if (receiveQueue_.size() < 2) return;
        receiveQueue_.pop_front();
        receiveQueue_.pop_front();
        push(ps2::ACKNOWLEDGE);
        break;
      default:
        receiveQueue_.pop_front();
        break;
    }
  }
}

void KeyboardBung::arm() {
  /* 空闲时主机放开了时钟线才会升高，等半个周期；收发期间每个半周期翻转一次。 */
  const bool idleRise = (state_ == STATE_IDLE || state_ == STATE_RECEIVE_REQUEST) && !clock_ && (control_ & 2U) != 0;
  const bool needed = state_ >= STATE_RECEIVE_START || idleRise;
  if (needed && halfEvent_ == hw::NO_EVENT) {
    const hw::MasterTime due = std::max(lastToggle_ + halfTicks_, scheduler_.now() + 1);
    halfEvent_ = scheduler_.scheduleAt(due, *this, 0);
  } else if (!needed && halfEvent_ != hw::NO_EVENT) {
    scheduler_.cancel(halfEvent_);
    halfEvent_ = hw::NO_EVENT;
  }
}

void KeyboardBung::onEvent(hw::MasterTime /*when*/, std::uint32_t /*tag*/) {
  halfEvent_ = hw::NO_EVENT;
  if (state_ >= STATE_RECEIVE_START) {
    toggleClock();
  } else if ((state_ == STATE_IDLE || state_ == STATE_RECEIVE_REQUEST) && !clock_ && (control_ & 2U) != 0) {
    clock_ = true;
    data_ = true;
    lastToggle_ = scheduler_.now();
  }
  settle();
}

/* ---------------------------------------------------------------- 按键 */

void KeyboardBung::reportKey(std::uint8_t keyCode, KeyEvent event) {
  const std::uint8_t code = SET1_TO_SET2[keyCode & 0x7FU];
  if (code == 0) return;
  const bool fakeShift = event != KeyEvent::Up && fakeShiftWanted && fakeShiftWanted(keyCode) && !current_[KEY_LEFT_SHIFT] && !current_[KEY_RIGHT_SHIFT];
  if (fakeShift) push(SET1_TO_SET2[KEY_LEFT_SHIFT]);
  if (event == KeyEvent::Hold) push(code);
  if (event != KeyEvent::Down) push(RELEASE_PREFIX);
  push(code);
  if (fakeShift) {
    push(RELEASE_PREFIX);
    push(SET1_TO_SET2[KEY_LEFT_SHIFT]);
  }
  setRequest(true);
  if (event != KeyEvent::Hold) holdTime_[keyCode] = 0;
  settle();
}

void KeyboardBung::pollFrame(bool releaseCodes) {
  previous_ = current_;
  for (unsigned keyCode = 0; keyCode < current_.size(); ++keyCode) current_[keyCode] = down_[keyCode];
  /* 同一帧里新按下的修饰键先发、松开的修饰键后发，按键才会带着修饰键的状态到达。 */
  for (unsigned keyCode = 0; keyCode < current_.size(); ++keyCode) {
    const auto key = static_cast<std::uint8_t>(keyCode);
    if (!repeats(key) && current_[keyCode] && !previous_[keyCode]) reportKey(key, KeyEvent::Down);
  }
  for (unsigned keyCode = 0; keyCode < current_.size(); ++keyCode) {
    const auto key = static_cast<std::uint8_t>(keyCode);
    if (!repeats(key) && current_[keyCode] != previous_[keyCode]) continue;
    if (current_[keyCode] && !previous_[keyCode]) {
      reportKey(key, KeyEvent::Down);
    } else if (!current_[keyCode] && previous_[keyCode] && releaseCodes) {
      reportKey(key, KeyEvent::Up);
    } else if (current_[keyCode] && previous_[keyCode] && releaseCodes) {
      if (!repeats(key)) continue;
      holdTime_[keyCode] += FRAME_MS;
      if (holdTime_[keyCode] > REPEAT_DELAY_MS && (holdTime_[keyCode] - REPEAT_DELAY_MS) % REPEAT_PERIOD_MS < FRAME_MS) reportKey(key, KeyEvent::Hold);
    }
  }
  for (unsigned keyCode = 0; keyCode < current_.size(); ++keyCode) {
    const auto key = static_cast<std::uint8_t>(keyCode);
    if (!repeats(key) && !current_[keyCode] && previous_[keyCode] && releaseCodes) reportKey(key, KeyEvent::Up);
  }
}

}  /* namespace ember::logic::hardware */
