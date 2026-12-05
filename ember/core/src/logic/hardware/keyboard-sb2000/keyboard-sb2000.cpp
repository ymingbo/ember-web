/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-sb2000.cpp
 * 说明：小霸王键盘的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/keyboard-sb2000/keyboard-sb2000.hpp"

#include <algorithm>
#include <cstring>

#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/keyboard/dik-scan-code.hpp"

namespace ember::logic::hardware {

namespace {

namespace hw = contracts::hardware;

constexpr std::uint8_t ACK = 0xFA;
constexpr std::uint8_t SELF_TEST_OK = 0xAA;
constexpr std::uint8_t EXTENDED_PREFIX = 0xE0;
/** 命令应答的延迟（毫秒）。 */
constexpr hw::MasterTime RESPONSE_DELAY_MS = 2;
/** 复位后自检结果的延迟（毫秒）。 */
constexpr hw::MasterTime SELF_TEST_DELAY_MS = 100;
/** 按键变化的检查间隔（毫秒）。 */
constexpr hw::MasterTime REPORT_INTERVAL_MS = 20;

}  /* namespace */

KeyboardSb2000::KeyboardSb2000(hw::Scheduler& scheduler, hw::MasterTime millisecondTicks) : scheduler_(scheduler), ms_(millisecondTicks) {
  if (ms_ < 1) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "1 毫秒的主时钟周期数必须大于 0");
}

std::optional<std::uint8_t> KeyboardSb2000::scanCodeFor(std::string_view code) {
  return shared::keyboard::dikScanCode(code, shared::keyboard::KeySet::Standard);
}

void KeyboardSb2000::setKey(std::uint8_t scanCode, bool down) { status_[scanCode] = down; }

void KeyboardSb2000::reset(bool power) {
  if (sendEvent_ != hw::NO_EVENT) scheduler_.cancel(sendEvent_);
  if (reportEvent_ != hw::NO_EVENT) scheduler_.cancel(reportEvent_);
  sendEvent_ = hw::NO_EVENT;
  reportEvent_ = hw::NO_EVENT;
  queue_.clear();
  working_ = false;
  waitingOption_ = false;
  command_ = 0;
  ledStatus_ = 0;
  scanCodeSet_ = 2;
  if (power) {
    status_.fill(false);
  }
  reported_ = status_;
}

void KeyboardSb2000::enqueue(std::uint8_t value, hw::MasterTime delay) {
  queue_.push_back(Pending{value, delay});
  pump();
}

void KeyboardSb2000::pump() {
  if (sendEvent_ != hw::NO_EVENT || queue_.empty()) return;
  sendEvent_ = scheduler_.scheduleAt(scheduler_.now() + queue_.front().delay, *this, TAG_SEND);
}

void KeyboardSb2000::handleCommand(std::uint8_t value) {
  if (waitingOption_) {
    waitingOption_ = false;
    if (command_ == 0xED) {
      ledStatus_ = value;
    } else if (command_ == 0xF0 && value != 0) {
      scanCodeSet_ = value;
      if (!working_) {
        working_ = true;
        reportEvent_ = scheduler_.scheduleAt(scheduler_.now() + REPORT_INTERVAL_MS * ms_, *this, TAG_REPORT);
      }
    }
    enqueue(ACK, RESPONSE_DELAY_MS * ms_);
    return;
  }
  switch (value) {
    case 0xED:
    case 0xF0:
    case 0xF3:
    case 0xFB:
    case 0xFC:
    case 0xFD:
      command_ = value;
      waitingOption_ = true;
      enqueue(ACK, RESPONSE_DELAY_MS * ms_);
      break;
    case 0xF2:
      enqueue(ACK, RESPONSE_DELAY_MS * ms_);
      enqueue(0x12, ms_);
      enqueue(0x34, ms_);
      break;
    case 0xFF:
      enqueue(ACK, RESPONSE_DELAY_MS * ms_);
      enqueue(SELF_TEST_OK, SELF_TEST_DELAY_MS * ms_);
      break;
    default:
      enqueue(ACK, RESPONSE_DELAY_MS * ms_);
      break;
  }
}

void KeyboardSb2000::sendByte(std::uint8_t value) { handleCommand(value); }

void KeyboardSb2000::onEvent(hw::MasterTime /*when*/, std::uint32_t tag) {
  if (tag == TAG_SEND) {
    sendEvent_ = hw::NO_EVENT;
    if (queue_.empty()) return;
    const std::uint8_t value = queue_.front().value;
    queue_.pop_front();
    if (receiver_ != nullptr) receiver_->receiveByte(value);
    pump();
    return;
  }
  reportEvent_ = scheduler_.scheduleAt(scheduler_.now() + REPORT_INTERVAL_MS * ms_, *this, TAG_REPORT);
  report();
}

void KeyboardSb2000::report() {
  /* 上一批字节还没有发完时不报告新的按键。 */
  if (!working_ || !queue_.empty() || sendEvent_ != hw::NO_EVENT) return;
  for (unsigned code = 0; code < status_.size(); ++code) {
    if (status_[code] == reported_[code]) continue;
    reported_[code] = status_[code];
    const bool pressed = status_[code];
    if (code < 0x80) {
      enqueue(static_cast<std::uint8_t>(pressed ? code : (code | 0x80)), 1);
    } else {
      enqueue(EXTENDED_PREFIX, 1);
      enqueue(static_cast<std::uint8_t>(pressed ? (code & 0x7F) : code), ms_);
    }
    return;
  }
}

}  /* namespace ember::logic::hardware */
