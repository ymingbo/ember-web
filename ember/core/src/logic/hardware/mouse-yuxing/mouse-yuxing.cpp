/*
 * ------------------------------------------------------------------------
 * 名称：mouse-yuxing.cpp
 * 说明：裕兴鼠标的实现：数据包的编码与逐位移出。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mouse-yuxing/mouse-yuxing.hpp"

#include <algorithm>

namespace ember::logic::hardware {

namespace {

/** 写 $4016 的位：位 0 是时钟，位 2 为 1 时不移位。 */
constexpr std::uint8_t WRITE_CLOCK = 0x01;
constexpr std::uint8_t WRITE_HOLD = 0x04;
/** 数据包第 1 个字节的固定位与按键位。 */
constexpr std::uint8_t PACKET_BASE = 0x40;
constexpr std::uint8_t PACKET_LEFT = 0x20;
constexpr std::uint8_t PACKET_RIGHT = 0x10;
/** 位移的范围（8 位有符号数）。 */
constexpr int DELTA_MAX = 127;
constexpr int DELTA_MIN = -128;
/** 一个字节里的数据位数。 */
constexpr unsigned DATA_BITS = 7;

}  // namespace

void MouseYuxing::reset() {
  count_ = 0;
  position_ = 0;
  clock_ = false;
  pendingX_ = 0;
  pendingY_ = 0;
  frameX_ = 0;
  frameY_ = 0;
  buttons_ = 0;
  frameButtons_ = 0;
  /* 【Web 移植补丁】指针状态是页面状态，不随 ROM 复位清零 ——
     清了要等用户再动一次鼠标才有 mousemove，
     这段时间里所有点击都无效。 */
}

void MouseYuxing::write(std::uint8_t value) {
  const bool clockHigh = (value & WRITE_CLOCK) != 0;
  if ((value & WRITE_HOLD) == 0 && !clock_ && clockHigh) {
    if (position_ >= count_) loadPacket();
    else ++position_;
  }
  clock_ = clockHigh;
}

std::uint8_t MouseYuxing::read() const {
  if (!clock_ || position_ >= count_) return 0;
  return bits_[position_] ? 0 : 1;
}

void MouseYuxing::move(int dx, int dy, std::uint8_t buttons) {
  pendingX_ += dx;
  pendingY_ += dy;
  buttons_ = buttons;
}

/* 【Web 移植补丁】绝对坐标入口：页面（未捕获的普通鼠标、触摸）只能给坐标，
   这里换算成位移流；已捕获 Pointer Lock 时仍走 move() 的真位移。 */
void MouseYuxing::setPointer(int absX, int absY, std::uint8_t buttons) {
  packetMotion_ = true;
  /* 只记录绝对值与按键，位移在 syncFrame() 里按"目标 - 当前"算。
     这样单帧位移再大也不会丢：没追完的下一帧接着追。 */
  targetX_ = std::clamp(absX, 0, 255);
  targetY_ = std::clamp(absY, 0, 239);
  buttons_ = buttons;
  /* 从位移模式切回绝对坐标模式时，pointerX_ 可能已经跑出 0..255
     （捕获/触摸期间无界累加过）。这一帧如果照常算"目标 - 当前"，
     pointerX_ 会被一下子拉回画面范围 —— 屏幕上就是光标猛地倒跳一大截。
     做法：切换的**第一帧直接把指针对齐到目标**，不产生位移。 */
  if (!pointerActive_) {
    pointerX_ = targetX_;
    pointerY_ = targetY_;
    pointerOldX_ = pointerX_;
    pointerOldY_ = pointerY_;
  }
  pointerActive_ = true;
}

void MouseYuxing::syncFrame() {
  if (packetMotion_) {
    // Web 1.3.3 的位移累计器：没有读包就不能扣除位移。
    if (pointerActive_) {
      pointerX_ += std::clamp(targetX_ - pointerX_, -MAX_STEP, MAX_STEP);
      pointerY_ += std::clamp(targetY_ - pointerY_, -MAX_STEP, MAX_STEP);
    } else {
      pointerX_ += pendingX_;
      pointerY_ += pendingY_;
      pendingX_ = 0;
      pendingY_ = 0;
    }
  } else {
    // 桌面默认保持上游语义：每帧锁存，相同帧重复取包返回同一位移。
    frameX_ = std::clamp(pendingX_, DELTA_MIN, DELTA_MAX);
    frameY_ = std::clamp(pendingY_, DELTA_MIN, DELTA_MAX);
    pendingX_ = 0;
    pendingY_ = 0;
  }
  frameButtons_ = buttons_;
}

void MouseYuxing::loadPacket() {
  if (packetMotion_) {
    // 只结算本次实际发送的部分；限幅后的余量留给后续数据包。
    frameX_ = std::clamp(pointerX_ - pointerOldX_, -MAX_STEP, MAX_STEP);
    frameY_ = std::clamp(pointerY_ - pointerOldY_, -MAX_STEP, MAX_STEP);
    pointerOldX_ += frameX_;
    pointerOldY_ += frameY_;
  }
  std::uint8_t first = PACKET_BASE;
  if ((frameButtons_ & BUTTON_LEFT) != 0) first = static_cast<std::uint8_t>(first | PACKET_LEFT);
  if ((frameButtons_ & BUTTON_RIGHT) != 0) first = static_cast<std::uint8_t>(first | PACKET_RIGHT);
  first = static_cast<std::uint8_t>(first | ((frameX_ >> 4) & 0x0C) | ((frameY_ >> 6) & 0x03));
  unsigned index = 0;
  appendByte(first, index);
  appendByte(static_cast<std::uint8_t>(frameY_ & 0x3F), index);
  appendByte(static_cast<std::uint8_t>(frameX_ & 0x3F), index);
  count_ = index;
  position_ = 0;
}

void MouseYuxing::appendByte(std::uint8_t data, unsigned& index) {
  bits_[index++] = false;
  for (unsigned bit = 0; bit < DATA_BITS; ++bit) {
    bits_[index++] = (data & 0x40U) != 0;
    data = static_cast<std::uint8_t>(data << 1);
  }
  bits_[index++] = true;
}

}  // namespace ember::logic::hardware
