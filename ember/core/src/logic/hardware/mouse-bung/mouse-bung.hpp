/*
 * ------------------------------------------------------------------------
 * 名称：mouse-bung.hpp
 * 说明：邦谷学习机的鼠标：累积界面送来的位移与按键，由主板每帧取走一份。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：位移一次最多取走 -128 到 127，超出的留在累积里等下一次；
 *       按键取现在的状态，位 0 左键、位 1 右键、位 2 中键；
 *       主板把取到的位移与按键编成 3 个字节放进系统程序读鼠标的内存里（见 bung-board.hpp）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "contracts/hardware/state-stream.hpp"
#include "shared/motion/motion-accumulator.hpp"

namespace ember::logic::hardware {

/** 邦谷的鼠标。 */
class MouseBung final {
 public:
  /** 界面的按键位。 */
  static constexpr std::uint8_t BUTTON_LEFT = 0x01;
  static constexpr std::uint8_t BUTTON_RIGHT = 0x02;
  static constexpr std::uint8_t BUTTON_MIDDLE = 0x04;
  /** 系统程序读的报告的字节数。 */
  static constexpr std::size_t REPORT_BYTES = 3;

  /** 取走的一份位移与按键。 */
  struct Report {
    std::int8_t dx{0};
    std::int8_t dy{0};
    std::uint8_t buttons{0};
  };

  /** 清空累积的位移，松开全部按键。 */
  void reset();
  /** 累积位移并记下现在的按键。 */
  void move(int dx, int dy, std::uint8_t buttons);
  /** 取走累积的位移（限在 -128 到 127，余下的留着）与现在的按键。 */
  Report take();
  /** 有没有还没取走的位移，或按键与 lastButtons 不同。 */
  [[nodiscard]] bool hasActivity(std::uint8_t lastButtons) const;

  /** 存档：还没取走的位移与现在按住的按键。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("MSBU"));
    out.i32(motion_.x());
    out.i32(motion_.y());
    out.u8(buttons_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("MSBU"));
    const int x = in.i32();
    const int y = in.i32();
    motion_.clear();
    motion_.add(x, y);
    buttons_ = in.u8();
  }

  /**
   * 把一份位移与按键编成系统程序读的 3 个字节。
   *
   * @param report 取走的位移与按键。
   * @return 依次放在 $FFAB、$FFAC、$FFAD 的字节。
   */
  [[nodiscard]] static std::array<std::uint8_t, REPORT_BYTES> encode(const Report& report);

 private:
  /** 还没取走的位移。 */
  shared::MotionAccumulator motion_;
  /** 现在按住的按键位。 */
  std::uint8_t buttons_{0};
};

}  /* namespace ember::logic::hardware */
