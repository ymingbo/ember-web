/*
 * ------------------------------------------------------------------------
 * 名称：text-typist.hpp
 * 说明：文字输入器：把按键序列（见 text-keys.hpp）按帧依次按下、松开，像人在机器键盘上手敲。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：方法只在模拟线程调用，状态不加锁。每个字符：
 *       带 Shift 的先按 Shift，再按键，松键，最后松 Shift，
 *       每步之间隔若干帧，机器的键盘扫描才不会漏键、也能分清连续相同的两个字符；
 *       用户还按着 Ctrl、Alt、Shift 时等他松开再按下一个字符（否则机器收到的是组合键）。
 *       机器断电、换了主机或被停止时结束，已按下的键被松开；
 *       结束时（含没有可输入的字符）调用一次结束回调。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <functional>
#include <set>
#include <string>

#include "contracts/hardware/machine.hpp"
#include "logic/input/text-keys.hpp"

namespace ember::logic::input {

/** 一次输入的结果。 */
struct TypingReport {
  /** 已经敲完的字符数。 */
  std::size_t typed{0};
  /** 不能输入而跳过的字符数。 */
  std::size_t skipped{0};
  /** 是否中途停止（没有敲完）。 */
  bool aborted{false};
};

/** 文字输入器。 */
class TextTypist {
 public:
  /** 按下一个键保持的帧数。 */
  static constexpr int KEY_HOLD_FRAMES = 6;
  /** 松开一个键之后等的帧数。 */
  static constexpr int KEY_RELEASE_FRAMES = 6;
  /** Shift 先于字符键按下、后于字符键松开的帧数。 */
  static constexpr int SHIFT_LEAD_FRAMES = 2;

  using FinishHandler = std::function<void(const TypingReport&)>;

  /** @param onFinished 一次输入结束时调用，在模拟线程上。 */
  explicit TextTypist(FinishHandler onFinished);

  /** 是否正在输入。 */
  [[nodiscard]] bool active() const { return active_; }

  /** 开始输入；没有可输入的字符时马上结束。调用前不能正在输入。 */
  void start(TypingPlan plan);

  /** 停止输入：松开已按下的键并结束；没有在输入时什么也不做。 */
  void abort(contracts::hardware::Machine& machine);

  /** 丢弃输入：主机换了或电源变了，不再碰主机，直接结束；没有在输入时什么也不做。 */
  void discard();

  /**
   * 主机每完成一帧调用一次：到点就发出下一步按键。
   * @param heldKeys 用户（经界面）现在按着的键，用来等他松开 Ctrl、Alt、Shift。
   */
  void frameCompleted(contracts::hardware::Machine& machine, const std::set<std::string>& heldKeys);

 private:
  void finish(bool aborted);

  FinishHandler onFinished_;
  bool active_{false};
  TypingPlan plan_;
  /** 正在敲第几个字符，及它的第几步。 */
  std::size_t index_{0};
  std::size_t phase_{0};
  std::size_t typed_{0};
  /** 距离下一步还要等的帧数。 */
  int waitFrames_{0};
  /** 输入器自己按着的字符键（为空表示没有）与 Shift。 */
  std::string pressedKey_;
  bool shiftPressed_{false};
};

}  // namespace ember::logic::input
