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
  /* 每帧只做两件事：推进位移累加器、刷新按键。
     **不碰 pointerOld** —— 那是"上次装包时的位置"，由 loadPacket() 独占更新。

     两条路，区别是位移从哪来：

     A) pointerActive_ 为真（未捕获，走绝对坐标）
        位移 = 目标 - 当前，每帧最多走 MAX_STEP，没追完的下一帧接着追。
        目标被 clamp 在 0..255，所以指针到画面边就停 —— 这是对的，
        因为此时电脑光标也在画面内，两边都到边。

     B) pointerActive_ 为假（已捕获 Pointer Lock，走纯位移）
        界面只给 dx/dy，没有任何绝对坐标。位移直接累加进 pointerX_，
        **不 clamp** —— 电脑光标在锁定下无限可动（不会撞边），
        而 pointerX_ 若被限制在 255，一旦累到边沿就再也走不动，
        表现就是"指针滑到某处就推不动了"。 */
  if (pointerActive_) {
    int dx = targetX_ - pointerX_;
    int dy = targetY_ - pointerY_;
    if (dx > MAX_STEP) dx = MAX_STEP; else if (dx < -MAX_STEP) dx = -MAX_STEP;
    if (dy > MAX_STEP) dy = MAX_STEP; else if (dy < -MAX_STEP) dy = -MAX_STEP;
    pointerX_ += dx;
    pointerY_ += dy;
  } else {
    /* 捕获模式：把界面送来的位移原样累进累加器，与上游 mouse_.move 同一语义。
       只在**这条分支**清零 pending：绝对坐标模式下没人消费它，
       若无条件清掉，将来有人调 move() 位移就被吞了。 */
    pointerX_ += pendingX_;
    pointerY_ += pendingY_;
    pendingX_ = 0;
    pendingY_ = 0;
  }
  frameButtons_ = buttons_;
}

void MouseYuxing::loadPacket() {
  /* 【Web 移植补丁】装包时结算位移，然后立刻把当前位置记成 old。
     old 只在这里更新、不在 syncFrame() 更新：ROM 可能隔一帧甚至几帧才读一轮包，
     如果 old 每帧都被刷新，两次装包之间积累的位移只剩最后一帧那一点 ——
     指针永远差一段，表现就是"有追的动作但追不到位置"。

     纯位移模式（pointerActive_ 为假）下，位移取 syncFrame 已累好的 pointerX_ 与
    pointerOld_ 之差，pointerOld_ 同样按包推进 —— 与绝对值模式共用同一套
    「当前 - 上次装包」结算，两条路的位移都来自 pointerX_，
    不能只在绝对值模式里算，否则捕获态下 frameX_/frameY_ 永远是 0，
    ROM 收到的位移一直是零，表现就是「捕获后点击有效但指针不动」。 */
  {
    int dx = pointerX_ - pointerOldX_;
    int dy = pointerY_ - pointerOldY_;
    /* 7 位编码装不下大位移：每包最多报 MAX_STEP，剩下的留着下一包继续。 */
    if (dx > MAX_STEP) dx = MAX_STEP; else if (dx < -MAX_STEP) dx = -MAX_STEP;
    if (dy > MAX_STEP) dy = MAX_STEP; else if (dy < -MAX_STEP) dy = -MAX_STEP;
    frameX_ = dx;
    frameY_ = dy;
    pointerOldX_ += dx;
    pointerOldY_ += dy;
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
