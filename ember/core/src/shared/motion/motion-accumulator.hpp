/*
 * ------------------------------------------------------------------------
 * 名称：motion-accumulator.hpp
 * 说明：鼠标位移的累积器：累加送来的位移，
 *       按次取走一份（每个方向限在给定范围内），取不完的留到下一次。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：各种鼠标模块共用；横向正为向右，纵向正为向下，取走后再换成各自数据包的方向与格式。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <algorithm>

namespace ember::shared {

/** 取走的一份位移。 */
struct Motion {
  /** 横向位移，正为向右。 */
  int dx{0};
  /** 纵向位移，正为向下。 */
  int dy{0};
};

/** 鼠标位移的累积器。 */
class MotionAccumulator {
 public:
  /** 累加一次位移。 */
  void add(int dx, int dy) {
    x_ += dx;
    y_ += dy;
  }

  /**
   * 取走一份位移：每个方向限在 low 到 high 之间，取走的部分从累积里扣掉。
   *
   * @param low 一个方向最小的取值。
   * @param high 一个方向最大的取值。
   * @return 取走的位移。
   */
  Motion take(int low, int high) {
    const Motion taken{std::clamp(x_, low, high), std::clamp(y_, low, high)};
    x_ -= taken.dx;
    y_ -= taken.dy;
    return taken;
  }

  /** 清空累积。 */
  void clear() {
    x_ = 0;
    y_ = 0;
  }

  /** 还没取走的横向与纵向位移。 */
  [[nodiscard]] int x() const { return x_; }
  [[nodiscard]] int y() const { return y_; }

 private:
  /** 还没取走的横向与纵向位移。 */
  int x_{0};
  int y_{0};
};

}  /* namespace ember::shared */
