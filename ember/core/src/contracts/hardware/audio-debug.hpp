/*
 * ------------------------------------------------------------------------
 * 名称：audio-debug.hpp
 * 说明：硬件契约：声音芯片的调试接口：各声道现在的状态，
 *       与按声道静音（静音的声道照常运行，只是不进混音）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：只在模拟线程使用；声道的顺序由声音芯片规定，静音掩码的位 0 对应第一个声道。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ember::contracts::hardware {

/** 一个声道现在的状态。 */
struct AudioChannelState {
  /** 声道名，如 pulse1、pulse2、triangle、noise、dmc。 */
  std::string name;
  /** 声道是否在发声（长度计数器没有归零；DMC 是还有样本要播）。 */
  bool active{false};
  /** 定时器的周期（寄存器里的值，不含芯片内部的倍率）；没有时为 0。 */
  std::uint32_t period{0};
  /** 现在的输出电平（方波与噪声 0 到 15，三角波 0 到 15，DMC 0 到 127）。 */
  std::uint32_t output{0};
  /** 是否被静音。 */
  bool muted{false};
};

/** 声音芯片的调试接口。 */
class AudioDebugPort {
 public:
  virtual ~AudioDebugPort() = default;

  /** 各声道现在的状态。 */
  [[nodiscard]] virtual std::vector<AudioChannelState> channelStates() const = 0;

  /** 设置被静音的声道（位 0 是第一个声道），多出的位忽略。 */
  virtual void setMuteMask(std::uint32_t mask) = 0;

  /** 现在被静音的声道。 */
  [[nodiscard]] virtual std::uint32_t muteMask() const = 0;
};

}  // namespace ember::contracts::hardware
