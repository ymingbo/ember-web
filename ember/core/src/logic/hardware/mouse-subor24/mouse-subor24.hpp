/*
 * ------------------------------------------------------------------------
 * 名称：mouse-subor24.hpp
 * 说明：小霸王学习卡的 24 位串口鼠标：累积界面送来的位移与按键，
 *       程序写 $4016 时装成一个 24 位的包，之后逐位移出。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：写 $4016 的低三位等于 1 时装包，之后每读一次移出一位，高位在先，24 位读完后不再有位；
 *       包的位：位 0-6 纵向位移（0-127），位 8-14 横向位移（0-127），位 16 向右、位 17 向左、
 *       位 18 向下、位 19 向上，位 21 在任一方向位移大于 1 时为 1，位 22 右键、位 23 左键；
 *       位移是累积的：一个包里放不下的部分留着，下一个包继续送；
 *       界面送来的位移先减半（保留最低位），使一像素的移动不会被舍掉；
 *       计数反相的变体把包的位 0-15 取反，方向与按键位照旧。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>

#include "contracts/hardware/state-stream.hpp"
#include "shared/motion/motion-accumulator.hpp"

namespace ember::logic::hardware {

/** 小霸王学习卡的 24 位串口鼠标。 */
class MouseSubor24 final {
 public:
  /** 界面的按键位。 */
  static constexpr std::uint8_t BUTTON_LEFT = 0x01;
  static constexpr std::uint8_t BUTTON_RIGHT = 0x02;
  /** 一个包的位数。 */
  static constexpr unsigned PACKET_BITS = 24;

  /**
   * @param invertCounts 是否把包的位 0-15（两个位移的大小）取反送出。
   */
  explicit MouseSubor24(bool invertCounts = false) : invertCounts_(invertCounts) {}

  /** 清空累积的位移与没有读完的包，松开全部按键。 */
  void reset();

  /**
   * 累积位移并记下现在的按键。
   *
   * @param dx 横向位移（正为向右，界面画面的像素）。
   * @param dy 纵向位移（正为向下）。
   * @param buttons 现在按住的按键位。
   */
  void move(int dx, int dy, std::uint8_t buttons);

  /** 写 $4016：低三位等于 1 时按现在的累积装一个新包。 */
  void write(std::uint8_t value);

  /** 读一位：包没有读完时是包的下一位（0 或 1），读完后一直是 0。 */
  [[nodiscard]] bool read();

  /** 包是否还有没有读走的位。 */
  [[nodiscard]] bool shifting() const { return bitPosition_ < PACKET_BITS; }

  /** 存档：正在移出的包与位置、还没放进包里的位移与按键。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("MSS4"));
    out.u32(packet_);
    out.u32(bitPosition_);
    out.i32(motion_.x());
    out.i32(motion_.y());
    out.u8(buttons_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("MSS4"));
    const std::uint32_t packet = in.u32();
    const std::uint32_t bitPosition = in.u32();
    const int x = in.i32();
    const int y = in.i32();
    const std::uint8_t buttons = in.u8();
    if (bitPosition > PACKET_BITS) throw contracts::hardware::StateReader::corrupt("串口鼠标的位置超出范围");
    packet_ = packet;
    bitPosition_ = bitPosition;
    motion_.clear();
    motion_.add(x, y);
    buttons_ = buttons;
  }

 private:
  /** 是否把包里两个位移的大小取反送出。 */
  bool invertCounts_;
  /** 正在移出的包。 */
  std::uint32_t packet_{0};
  /** 下一次移出的位序号；等于 PACKET_BITS 时包已经读完。 */
  unsigned bitPosition_{PACKET_BITS};
  /** 还没放进包里的位移（已减半）。 */
  shared::MotionAccumulator motion_;
  /** 现在按住的按键位。 */
  std::uint8_t buttons_{0};
};

}  /* namespace ember::logic::hardware */
