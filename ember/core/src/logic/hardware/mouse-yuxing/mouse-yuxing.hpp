/*
 * ------------------------------------------------------------------------
 * 名称：mouse-yuxing.hpp
 * 说明：裕兴学习机的鼠标：经 $4016、$4017 的数据位 0 串行输出 3 个字节的数据包，由写 $4016 的位 0 上升沿一位一位移出。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：接口只有两个动作：写 $4016（write）与读数据位（read，$4016 与 $4017 的位 0 相同）；
 *       移位：写入的位 2 为 0、位 0 由 0 变 1（上升沿）时，如果移位寄存器是空的，就装入一个新的数据包（这一次不移出），否则移出一位；
 *       数据包：3 个字节，每个字节 9 位——起始位 0、7 个数据位（高位在前）、停止位 1；
 *       第 1 个字节 = $40 | 左键 $20 | 右键 $10 | 横向位移的位 7、6（放在位 3、2）| 纵向位移的位 7、6（放在位 1、0），第 2 个字节是纵向位移的低 6 位，第 3 个字节是横向位移的低 6 位；
 *       读：上次写入的位 0 为 1 且移位寄存器不空时，给出当前位的反相，否则为 0；
 *       位移的单位是屏幕像素；移动事件的位移与按键先累加，每帧开始（syncFrame）时锁存成这一帧的位移与按键（位移限在 -128 到 127），同一帧里装的每个数据包都带这一帧的值，不因装包而清零。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>

#include "contracts/hardware/state-stream.hpp"

namespace ember::logic::hardware {

/** 裕兴鼠标。 */
class MouseYuxing final {
 public:
  /** 按键位：左键、右键。 */
  static constexpr std::uint8_t BUTTON_LEFT = 0x01;
  static constexpr std::uint8_t BUTTON_RIGHT = 0x02;
  /** 一个数据包的位数。 */
  static constexpr unsigned PACKET_BITS = 27;

  /** 清空移位寄存器、位移与按键（上电与复位时）。 */
  void reset();

  /** 写 $4016。 */
  void write(std::uint8_t value);

  /** 读数据位（0 或 1），对应读 $4016 与 $4017 的位 0。 */
  [[nodiscard]] std::uint8_t read() const;

  /**
   * 鼠标移动或按键变化。
   * @param dx 横向位移（屏幕像素，向右为正），累加到下一帧。
   * @param dy 纵向位移（向下为正），同上。
   * @param buttons 当前按住的按键位（BUTTON_*）。
   */
  void move(int dx, int dy, std::uint8_t buttons);

  /**
   * 【Web 移植补丁】按画面绝对坐标移动（0~255 / 0~239）。
   *
   * 浏览器未捕获 Pointer Lock 时只能给页面坐标，没有位移可给；
   * 这里记录目标，由 syncFrame() 每帧按「目标 - 当前」算位移逐步逼近，
   * 快速甩动不会因单帧位移超限而丢掉未走完的部分。
   *
   * 上游只有纯位移的 move()，桌面版没有绝对坐标模式；
   * Web 版的普通（未捕获）鼠标只能给页面坐标，必须自己换算成位移流。
   */
  void setPointer(int absX, int absY, std::uint8_t buttons);

  /** 光标离开画面：停止推进虚拟指针。 */
  void releasePointer() { pointerActive_ = false; }

  /** Web 模式沿用 1.3.3：在装包时结算位移；桌面默认仍按帧锁存。 */
  void setPacketMotion(bool enabled) { packetMotion_ = enabled; }

  /**
   * Web 虚拟指针每帧推进及每包发送的最大位移。
   * 协议编码范围是 -128..127；Web 沿用 1.3.3 的 48 像素限幅，
   * 超出本包限幅的位移保留到后续包，不在帧推进时扣除。
   */
  static constexpr int MAX_STEP = 48;

  /** 每帧开始时调用：把累加的位移与当前的按键锁存成这一帧的值，累加清零。 */
  void syncFrame();

  /** 移位寄存器里还剩的位数，供测试。 */
  [[nodiscard]] unsigned bitsLeft() const { return count_ - position_; }

  /** 存档：移位寄存器、位移与按键。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("MSYX"));
    for (const bool bit : bits_) out.boolean(bit);
    out.u32(count_);
    out.u32(position_);
    out.boolean(clock_);
    out.i32(pendingX_);
    out.i32(pendingY_);
    out.i32(frameX_);
    out.i32(frameY_);
    out.u8(frameButtons_);
    out.u8(buttons_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("MSYX"));
    for (bool& bit : bits_) bit = in.boolean();
    count_ = in.u32();
    position_ = in.u32();
    clock_ = in.boolean();
    pendingX_ = in.i32();
    pendingY_ = in.i32();
    frameX_ = in.i32();
    frameY_ = in.i32();
    frameButtons_ = in.u8();
    buttons_ = in.u8();
    if (count_ > PACKET_BITS || position_ > count_) throw contracts::hardware::StateReader::corrupt("鼠标的移位寄存器超出范围");
  }

 private:
  /** 装入一个新的数据包。 */
  void loadPacket();
  /** 追加一个字节（起始位、7 个数据位、停止位）。 */
  void appendByte(std::uint8_t data, unsigned& index);

  std::array<bool, PACKET_BITS> bits_{};
  unsigned count_{0};
  unsigned position_{0};
  bool clock_{false};
  /** 累加中的位移（下一帧用）。 */
  int pendingX_{0};
  int pendingY_{0};
  /** 这一帧锁存的位移与按键。 */
  int frameX_{0};
  int frameY_{0};
  std::uint8_t frameButtons_{0};
  /** 最近一次事件里按住的按键。 */
  std::uint8_t buttons_{0};

  /* ---- 绝对坐标模式：虚拟指针向目标逼近（Web 移植补丁） ---- */
  /** 页面送来的目标位置（ROM 坐标系）。 */
  int targetX_{0};
  int targetY_{0};
  /** 虚拟指针当前位置。 */
  int pointerX_{0};
  int pointerY_{0};
  /** 上次装包时的指针位置（算这一段位移用）。 */
  int pointerOldX_{0};
  int pointerOldY_{0};
  /** 是否处于绝对坐标模式：页面送了坐标就为真，切到位移模式时清零。 */
  bool pointerActive_{false};
  bool packetMotion_{false};
};

}  // namespace ember::logic::hardware
