#include "bootstrap/machines/yuxing/yuxing-modem-port.hpp"

namespace ember::bootstrap {
namespace hw = contracts::hardware;
namespace {
constexpr std::uint16_t DATA_OUT = 0x4016;
constexpr std::uint16_t DATA_IN = 0x4017;
constexpr std::size_t FIFO_LIMIT = 4096;
constexpr unsigned BYTE_BITS = 8;
// Allow the guest IRQ handler to finish and re-enter its receive loop.
// 1100 was the original safe value; 550 doubles the transfer rate and the
// FIFO absorbs bursts, so no bytes can be lost at this pace.
constexpr hw::MasterTime RX_GAP_CPU_CYCLES = 550;
constexpr hw::MasterTime TX_TIMEOUT_CPU_CYCLES = 300;
// The Yuxing mouse polls with STA $4016 (0), LDA #1, STA $4016 (1).
constexpr hw::MasterTime MOUSE_CLOCK_CPU_CYCLES = 6;
}

void YuxingModemPort::enable(bool enabled) {
  reset();
  enabled_ = enabled;
}

void YuxingModemPort::reset() {
  if (event_ != hw::NO_EVENT) scheduler_.cancel(event_);
  event_ = hw::NO_EVENT;
  irq_.set(false);
  sent_.clear();
  previousWrite_ = 0xff;
  mouseClock_ = false;
  incoming_.clear();
  calls_.clear();
  noticeByte_ = 0;
  noticeRead_ = 0;
  noticeStart_ = false;
  receiverOn_ = false;
  txPosition_ = 0;
  rxBit_ = BYTE_BITS;
}

bool YuxingModemPort::receive(std::uint8_t value) {
  if (!enabled_ || incoming_.size() >= FIFO_LIMIT) return false;
  incoming_.push_back(value);
  scheduleReceive();
  return true;
}

bool YuxingModemPort::receiveCall(const std::uint8_t* data, std::size_t size) {
  if (!enabled_ || !data || size == 0 || size > 128 || calls_.size() >= 24) return false;
  calls_.emplace_back(data, data + size);
  return true;
}

int YuxingModemPort::takeSent() {
  if (sent_.empty()) return -1;
  const int value = sent_.front();
  sent_.pop_front();
  return value;
}

void YuxingModemPort::scheduleReceive() {
  if (receiverOn_ && !incoming_.empty() && rxBit_ == BYTE_BITS && event_ == hw::NO_EVENT)
    event_ = scheduler_.scheduleAt(scheduler_.now() + RX_GAP_CPU_CYCLES * cpuTicks_, *this, 0);
}

void YuxingModemPort::onEvent(hw::MasterTime, std::uint32_t) {
  event_ = hw::NO_EVENT;
  if (!receiverOn_ || incoming_.empty()) return;
  rxByte_ = incoming_.front();
  incoming_.pop_front();
  rxBit_ = 0;
  irq_.set(true);
}

hw::BusRead YuxingModemPort::read(std::uint16_t address) {
  hw::BusRead result = input_.read(address);
  if (!enabled_ || mouseClock_) {
    const auto signal = mouse_.read(address);
    result.value |= static_cast<std::uint8_t>(signal.value & signal.drivenMask);
    result.drivenMask |= signal.drivenMask;
    return result;
  }
  if (address != DATA_IN) return result;
  // $4017 bit 0 is BUSY. Bit 1 carries LSB-first data during the receive IRQ.
  result.value &= static_cast<std::uint8_t>(~0x03U);
  result.drivenMask |= 0x03;
  if (rxBit_ < BYTE_BITS && receiverOn_) {
    irq_.set(false);
    result.value |= static_cast<std::uint8_t>(((rxByte_ >> rxBit_++) & 1U) << 1);
    scheduleReceive();
  } else if (receiverOn_ && !calls_.empty() && incoming_.empty()) {
    // The guest's polling reader sees a low start bit and then lowers $4016.
    noticeStart_ = true;
  } else if (noticeRead_ != 0) {
    // Two start-bit checks, eight LSB-first samples, then a high stop bit.
    constexpr std::uint8_t NOTICE[] = {0x60, 0x08};
    if (noticeRead_ >= 3 && noticeRead_ <= 10)
      result.value |= static_cast<std::uint8_t>(((NOTICE[noticeByte_] >> (noticeRead_ - 3)) & 1U) << 1);
    if (noticeRead_++ == 11) {
      result.value |= 0x02;
      noticeRead_ = 0;
      if (++noticeByte_ == 2) {
        noticeByte_ = 0;
        const auto& call = calls_.front();
        incoming_.insert(incoming_.end(), call.begin(), call.end());
        calls_.pop_front();
      }
    }
  }
  return result;
}

void YuxingModemPort::write(std::uint16_t address, std::uint8_t value) {
  input_.write(address, value);
  if (address != DATA_OUT) return;
  if (!enabled_) {
    mouse_.write(address, value);
    return;
  }
  const auto now = scheduler_.now();
  const auto elapsed = now - lastWrite_;
  mouseClock_ = previousWrite_ == 0 && value == 1 && elapsed == MOUSE_CLOCK_CPU_CYCLES * cpuTicks_;
  lastWrite_ = now;
  previousWrite_ = value;
  if (mouseClock_) {
    mouse_.write(address, 0);
    mouse_.write(address, 1);
    return;
  }
  if (elapsed > TX_TIMEOUT_CPU_CYCLES * cpuTicks_) txPosition_ = 0;

  if (value == 1) {
    noticeStart_ = false;
    noticeRead_ = 0;
    txPosition_ = 0;
    receiverOn_ = true;
    scheduleReceive();
    return;
  }
  if (receiverOn_) {
    if (value == 0 && noticeStart_) noticeRead_ = 1;
    noticeStart_ = false;
    receiverOn_ = false;
    irq_.set(false);
    rxBit_ = BYTE_BITS;
  }
  if (value != 0 && value != 2) {
    txPosition_ = 0;
    return;
  }
  if (txPosition_ == 0) {
    if (value == 2) {
      txPosition_ = 1;
      txByte_ = 0;
    }
    return;
  }
  if (txPosition_ <= BYTE_BITS) {
    // The guest complements the byte before putting each bit on the wire.
    if (value == 0) txByte_ |= static_cast<std::uint8_t>(1U << (txPosition_ - 1));
    ++txPosition_;
    return;
  }
  if (value == 0 && sent_.size() < FIFO_LIMIT) sent_.push_back(txByte_);
  txPosition_ = 0;
}

}  // namespace ember::bootstrap
