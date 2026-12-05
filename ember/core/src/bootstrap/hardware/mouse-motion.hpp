/*
 * ------------------------------------------------------------------------
 * 名称：mouse-motion.hpp
 * 说明：把界面送来的鼠标事件换成鼠标模块用的整数位移与按键：机型与卡带设备共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：界面送来的位移带小数（单位是标准帧的像素）；凑不够 1 个单位的部分留到下一次，不丢也不放大；
 *       鼠标离开画面时清掉留下的小数，并松开全部按键；滚轮与鼠标无关。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>

#include "contracts/hardware/input-event.hpp"

namespace ember::bootstrap::hardware {

/** 一次要交给鼠标模块的位移与按键。 */
struct MouseStep {
  /** 横向位移，正为向右。 */
  int dx{0};
  /** 纵向位移，正为向下。 */
  int dy{0};
  /** 左键是否按着。 */
  bool left{false};
  /** 右键是否按着。 */
  bool right{false};
  /** 中键是否按着。 */
  bool middle{false};
};

/** 鼠标事件到整数位移的换算，留着凑不够 1 个单位的小数。 */
class MouseMotion {
 public:
  /**
   * 处理一个鼠标事件。
   *
   * @param input 界面送来的鼠标事件。
   * @return 要交给鼠标模块的一步；滚轮返回空。
   */
  std::optional<MouseStep> take(const contracts::hardware::MouseInput& input);

  /** 清掉留下的小数（上电与复位时）。 */
  void reset();

 private:
  /** 还没凑够 1 个单位的横向与纵向位移。 */
  double remainderX_{0};
  double remainderY_{0};
};

/**
 * 按鼠标事件记下插在手柄插座上的鼠标是否接通：界面捕获鼠标后才送移动与按键，放开时送 Leave；
 * 滚轮不改变接通状态。
 */
inline void noteConnection(const contracts::hardware::MouseInput& input, bool& connected) {
  if (input.kind == contracts::hardware::MouseKind::Leave) {
    connected = false;
  } else if (input.kind != contracts::hardware::MouseKind::Wheel) {
    connected = true;
  }
}

}  /* namespace ember::bootstrap::hardware */
