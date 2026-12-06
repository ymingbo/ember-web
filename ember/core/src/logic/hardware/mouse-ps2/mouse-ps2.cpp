/*
 * ------------------------------------------------------------------------
 * 名称：mouse-ps2.cpp
 * 说明：直接接在输入口线上的 PS/2 鼠标的实现，见 mouse-ps2.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：时钟约 11 kHz，在 PS/2 的范围内；程序用循环等边沿，每圈约 14 个 CPU 周期，
 *       所以时钟的每半个周期取 80 个 CPU 周期，程序来得及在边沿之后响应。
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mouse-ps2/mouse-ps2.hpp"

#include <optional>

#include "shared/ps2/ps2-protocol.hpp"

namespace ember::logic::hardware {

namespace {

namespace ps2 = shared::ps2;

/** 时钟半个周期与一个周期的 CPU 周期数。 */
constexpr std::uint64_t HALF_PERIOD = 80;
constexpr std::uint64_t PERIOD = HALF_PERIOD * 2;
/** 主机拉低数据线到鼠标给第一个时钟脉冲的间隔。 */
constexpr std::uint64_t REQUEST_DELAY = 40;
/** 应答之后到回应的第一个字节的间隔。 */
constexpr std::uint64_t REPLY_DELAY = 400;
/** 回应的字节之间的间隔。 */
constexpr std::uint64_t BYTE_GAP = 200;
/** 回应里一个字节占的 CPU 周期数：一帧的位加字节间隔。 */
constexpr std::uint64_t FRAME_CYCLES = PERIOD * ps2::FRAME_BITS + BYTE_GAP;
/** 主机发命令时鼠标给出的时钟脉冲数：一帧的位加一个应答。 */
constexpr unsigned RECEIVE_PULSES = ps2::FRAME_BITS + 1;
/** 界面一次送来的位移放完所用的 CPU 周期数，约一帧。 */
constexpr std::uint64_t RELEASE_CYCLES = 29000;
/** 一个包里一个方向最多送出的位移；放不下的留到下一个包。 */
constexpr int PACKET_LIMIT = 127;
/** 数据包第 1 个字节里恒为 1 的位与三个按键位。 */
constexpr std::uint8_t PACKET_ALWAYS_SET = 0x08;
constexpr std::uint8_t PACKET_RIGHT = 0x01;
constexpr std::uint8_t PACKET_LEFT = 0x02;
constexpr std::uint8_t PACKET_MIDDLE = 0x04;
/** 读设备号时回的设备号：普通鼠标。 */
constexpr std::uint8_t DEVICE_ID = 0x00;
/** 写 $4016 的位：位 2 为 1 时主机放开数据线并读数据线，位 0 是主机驱动的数据线电平。 */
constexpr std::uint8_t OUT_SELECT_DATA = 0x04;
constexpr std::uint8_t OUT_DATA = 0x01;
/** 上电时主机不动线：放开数据线，电平为高。 */
constexpr std::uint8_t OUT_IDLE = OUT_SELECT_DATA | OUT_DATA;

}  /* namespace */

/** 总线回到空闲，位移、回应、按键全部清空。 */
void MousePs2::reset() {
  state_ = State::Idle;
  out_ = OUT_IDLE;
  requestAt_ = 0;
  requestPending_ = false;
  receiveStart_ = 0;
  receiveNext_ = 1;
  receiveBits_ = 0;
  transmitStart_ = 0;
  transmitLength_ = 0;
  transmitData_.fill(0);
  clearMovement();
  windowStart_ = 0;
  replyX_ = 0;
  replyY_ = 0;
  buttons_ = 0;
}

/** 清掉还没送出的位移（鼠标收到复位命令时）；按键是手上的状态，保持。 */
void MousePs2::clearMovement() {
  accumulated_.clear();
  windowX_ = 0;
  windowY_ = 0;
  releasedX_ = 0;
  releasedY_ = 0;
}

/** 新到的位移与上一个窗口里还没放出的部分合并，一起从现在起重新按时间放出，一帧里到达多个位移不会一下子全变成大块。 */
void MousePs2::addMovement(int dx, int dy, std::uint64_t now) {
  if (dx == 0 && dy == 0) return;
  releaseMovement(now);
  windowX_ = windowX_ - releasedX_ + dx;
  windowY_ = windowY_ - releasedY_ + dy;
  releasedX_ = 0;
  releasedY_ = 0;
  windowStart_ = now;
}

/** 按到达之后经过的时间比例，把窗口里的位移放进累积；时刻早于到达时刻时一点也不放。 */
void MousePs2::releaseMovement(std::uint64_t now) {
  const double part = now <= windowStart_ ? 0.0 : now >= windowStart_ + RELEASE_CYCLES ? 1.0 : static_cast<double>(now - windowStart_) / static_cast<double>(RELEASE_CYCLES);
  const int x = static_cast<int>(windowX_ * part);
  const int y = static_cast<int>(windowY_ * part);
  accumulated_.add(x - releasedX_, y - releasedY_);
  releasedX_ = x;
  releasedY_ = y;
}

void MousePs2::move(int dx, int dy, std::uint8_t buttons, std::uint64_t now) {
  addMovement(dx, dy, now);
  buttons_ = buttons;
}

/** 第 index 个时钟脉冲的下降沿时刻，index 从 1 数起。 */
std::uint64_t MousePs2::receiveFall(unsigned index) const { return receiveStart_ + static_cast<std::uint64_t>(index - 1) * PERIOD; }

/** 第 index 个时钟脉冲的上升沿时刻。 */
std::uint64_t MousePs2::receiveRise(unsigned index) const { return receiveFall(index) + HALF_PERIOD; }

/** 排一个回应：从 at 起逐个字节发送。 */
void MousePs2::reply(std::uint64_t at, std::initializer_list<std::uint8_t> bytes) {
  transmitLength_ = 0;
  for (const std::uint8_t byte : bytes) transmitData_[transmitLength_++] = byte;
  transmitStart_ = at;
  state_ = State::Transmit;
}

/** 取消还没送完的回应：它带着的位移退回累积。 */
void MousePs2::cancelReply() {
  if (state_ == State::Transmit) accumulated_.add(replyX_, replyY_);
  replyX_ = 0;
  replyY_ = 0;
}

/** 把累积的位移取一份（每个方向限在 -127 到 127）装成三字节的包；纵向在包里向上为正。 */
void MousePs2::packReadData(std::array<std::uint8_t, 3>& packet) {
  const shared::Motion taken = accumulated_.take(-PACKET_LIMIT, PACKET_LIMIT);
  const int dx = taken.dx;
  const int dy = -taken.dy;
  replyX_ = taken.dx;
  replyY_ = taken.dy;
  int first = dy;
  int second = dx;
  if (xFirst_) {
    first = -dx;
    second = -dy;
  }
  const auto buttons = static_cast<std::uint8_t>(PACKET_ALWAYS_SET | ((buttons_ & BUTTON_RIGHT) != 0 ? PACKET_RIGHT : 0) |
                                                 ((buttons_ & BUTTON_LEFT) != 0 ? PACKET_LEFT : 0) |
                                                 ((buttons_ & BUTTON_MIDDLE) != 0 ? PACKET_MIDDLE : 0));
  packet = ps2::movementPacket(buttons, first, second);
}

/** 收到一个命令：按命令排回应，at 是命令收完的时刻，now 是现在。 */
void MousePs2::receiveCommand(std::uint8_t command, std::uint64_t at, std::uint64_t now) {
  at += REPLY_DELAY;
  replyX_ = 0;
  replyY_ = 0;
  switch (command) {
    case ps2::COMMAND_READ_DATA: {
      releaseMovement(now);
      std::array<std::uint8_t, 3> packet{};
      packReadData(packet);
      reply(at, {ps2::ACKNOWLEDGE, packet[0], packet[1], packet[2]});
      break;
    }
    case ps2::COMMAND_RESET:
      clearMovement();
      reply(at, {ps2::ACKNOWLEDGE, ps2::SELF_TEST_PASSED, DEVICE_ID});
      break;
    case ps2::COMMAND_GET_DEVICE_ID:
      reply(at, {ps2::ACKNOWLEDGE, DEVICE_ID});
      break;
    default:
      reply(at, {ps2::ACKNOWLEDGE});
      break;
  }
}

/** 把总线推进到 now：处理主机的请求、收完命令、送完回应；主机的数据线取自上一次写之后的状态。 */
void MousePs2::advance(std::uint64_t now) {
  while (true) {
    switch (state_) {
      case State::Idle:
        if (requestPending_ && now >= requestAt_) {
          requestPending_ = false;
          state_ = State::Receive;
          receiveStart_ = requestAt_;
          receiveNext_ = 1;
          receiveBits_ = 0;
          continue;
        }
        return;

      case State::Receive:
        while (receiveNext_ <= ps2::FRAME_BITS && receiveRise(receiveNext_) <= now) {
          const std::uint16_t bit = hostHoldsDataLow() ? 0 : 1;
          if (receiveNext_ == 1 && bit != 0) {
            /* 第一个时钟之前主机就放开了数据线：没有东西要收。 */
            state_ = State::Idle;
            return;
          }
          receiveBits_ = static_cast<std::uint16_t>(receiveBits_ | (bit << (receiveNext_ - 1)));
          ++receiveNext_;
        }
        if (receiveNext_ > ps2::FRAME_BITS && receiveRise(RECEIVE_PULSES) <= now) {
          state_ = State::Idle;
          if (const std::optional<std::uint8_t> command = ps2::decodeFrame(receiveBits_)) {
            receiveCommand(*command, receiveRise(RECEIVE_PULSES), now);
          }
          continue;
        }
        return;

      case State::Transmit:
        if (now >= transmitStart_ + FRAME_CYCLES * transmitLength_) {
          replyX_ = 0;
          replyY_ = 0;
          state_ = State::Idle;
          continue;
        }
        return;
    }
  }
}

/** 时钟线现在是否为低：收命令时在每个脉冲的低电平段，发回应时在每位的后半段。 */
bool MousePs2::isClockLow(std::uint64_t now) const {
  if (state_ == State::Receive) {
    for (unsigned index = 1; index <= RECEIVE_PULSES; ++index) {
      if (now >= receiveFall(index) && now < receiveRise(index)) return true;
    }
  } else if (state_ == State::Transmit && now >= transmitStart_) {
    const std::uint64_t offset = (now - transmitStart_) % FRAME_CYCLES;
    return offset < PERIOD * ps2::FRAME_BITS && (offset % PERIOD) >= HALF_PERIOD;
  }
  return false;
}

/** 鼠标现在是否把数据线拉低：收命令时最后一个脉冲是应答，发回应时按帧里各位给出。 */
bool MousePs2::isMouseHoldingDataLow(std::uint64_t now) const {
  if (state_ == State::Receive) return now >= receiveFall(RECEIVE_PULSES) && now < receiveRise(RECEIVE_PULSES);
  if (state_ == State::Transmit && now >= transmitStart_) {
    const std::uint64_t elapsed = now - transmitStart_;
    const std::uint8_t byte = transmitData_[elapsed / FRAME_CYCLES];
    const auto bit = static_cast<unsigned>((elapsed % FRAME_CYCLES) / PERIOD);
    if (bit < ps2::FRAME_BITS) return !ps2::frameBit(byte, bit);
  }
  return false;
}

/** 主机写 $4016：先把鼠标推进到现在，再记下新的线电平；数据线被主机拉低就是一次发送请求。 */
void MousePs2::write(std::uint8_t value, std::uint64_t now) {
  advance(now);
  const bool wasLow = hostHoldsDataLow();
  out_ = value;
  if (hostHoldsDataLow() && !wasLow && state_ != State::Receive) {
    /* 发送请求优先于鼠标本来要说的话。 */
    cancelReply();
    state_ = State::Idle;
    requestPending_ = true;
    requestAt_ = now + REQUEST_DELAY;
  } else if (!hostHoldsDataLow()) {
    requestPending_ = false;
  }
}

/** 主机读 $4017 位 0：位 2 为 0 读时钟线，为 1 读数据线（鼠标与主机谁拉低都算低）。 */
bool MousePs2::read(std::uint64_t now) {
  advance(now);
  return (out_ & OUT_SELECT_DATA) != 0 ? (isMouseHoldingDataLow(now) || hostHoldsDataLow()) : isClockLow(now);
}

}  /* namespace ember::logic::hardware */
