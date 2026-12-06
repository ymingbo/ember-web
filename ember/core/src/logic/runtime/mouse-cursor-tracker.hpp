/*
 * ------------------------------------------------------------------------
 * 名称：mouse-cursor-tracker.hpp
 * 说明：识别画面上跟着鼠标走的机器光标，告诉界面现在有没有。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-02
 * 备注：光标是 OAM 里的一个精灵。捕获鼠标期间，用户移动一段鼠标、停下之后，跟着鼠标位移走的精灵就是光标；
 *       机器在程序繁忙时会丢鼠标包、有的程序把位移放大、光标还被限制在范围里，
 *       所以光标走的路不一定等于位移，只要同向、比例在一定范围里就算跟着走；
 *       认出后每帧看它是否可见。界面不需要知道“现在有没有光标”，只需要知道
 *       “已确认没有光标”（cursorLost）：光标认出后看不到了，或者连续几段移动里都没有精灵跟着走（DOS、游戏）。
 *       还没移动过鼠标时不确定，不算丢失。只在模拟线程使用。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "contracts/hardware/input-event.hpp"

namespace ember::logic::runtime {

/** OAM 的字节数：64 个精灵，每个 4 字节（Y、图块、属性、X）。 */
inline constexpr std::size_t MOUSE_CURSOR_OAM_SIZE = 256;

/** 机器鼠标光标的识别。 */
class MouseCursorTracker {
 public:
  /** 换了主机、复位或断电：忘掉识别结果。 */
  void reset();

  /**
   * 界面送来一次鼠标移动：位移累计进当前这一段移动。
   * @param move Move 事件；位移为 0 的不算。
   */
  void onMove(const contracts::hardware::MouseInput& move);

  /**
   * 一帧画面完成：用这一帧的 OAM 判断一段移动里哪个精灵是光标、更新它是否可见。
   * @param oam 这一帧的 OAM，MOUSE_CURSOR_OAM_SIZE 字节。
   */
  void onFrame(std::span<const std::uint8_t> oam);

  /**
   * 用户释放了鼠标（界面发来 Leave）：忘掉“连续几段移动都没有精灵跟着走”的记录和已认出的光标，
   * 下次捕获重新判断（程序可能已经换了画面，光标换成别的精灵，或从 DOS 换成带光标的程序）。
   */
  void onLeave() {
    failedBursts_ = 0;
    confirmed_ = false;
    tracked_ = -1;
    misses_ = 0;
    visible_ = false;
  }

  /** 已确认机器现在没有跟着鼠标走的光标：认出的光标这一帧不可见，或连续几段移动都找不到光标。 */
  [[nodiscard]] bool cursorLost() const { return (confirmed_ && !visible_) || failedBursts_ >= MAX_FAILED_BURSTS; }

  /** 用户停下后等多少帧再判断：机器收鼠标包、程序更新精灵都有延迟。 */
  static constexpr unsigned SETTLE_FRAMES = 10;
  /**
   * 一段移动的位移在任一轴上至少这么大才拿来判断；
   * 有的机器对慢速移动的响应很弱，太小的位移精灵可能一点没动。
   */
  static constexpr double MIN_MOTION = 24.0;
  /** 精灵位移与鼠标位移允许的误差：固定部分，再加位移的百分之五；在这个误差里算“完全一致”。 */
  static constexpr double MATCH_TOLERANCE = 2.0;
  /** 位移不到这么大的轴不比比例，只要求没有走过头。 */
  static constexpr double MIN_AXIS_MOTION = 4.0;
  /**
   * 光标走的路与鼠标位移之比的范围：程序繁忙时机器会丢鼠标包，光标走得比位移少；
   * 有的机器对慢速移动按很小的比例走（奔力鼠标卡慢移时约 0.08）；有的程序会把位移放大。
   * 在这个范围里且同向就算跟着鼠标走。
   */
  static constexpr double MIN_RATIO = 0.04;
  static constexpr double MAX_RATIO = 4.0;
  /** 与位移相符的精灵多于这个数，当作整屏滚动而不是光标。 */
  static constexpr unsigned MAX_MATCHES = 8;
  /** 连续几段移动里光标精灵都对不上，就放弃它。 */
  static constexpr unsigned MAX_MISSES = 2;
  /** 还没认出光标时，连续这么多段移动都找不到跟着走的精灵，就确认没有光标。 */
  static constexpr unsigned MAX_FAILED_BURSTS = 3;

 private:
  using Oam = std::array<std::uint8_t, MOUSE_CURSOR_OAM_SIZE>;

  /** 记一次送出的位移：开始或延续一段移动。 */
  void noteMotion(double dx, double dy);
  void judgeMotion(std::span<const std::uint8_t> oam);
  void updateCursor(std::span<const std::uint8_t> oam);

  /** 是否在一段移动之中（已有位移送出，还没判断）。 */
  bool moving_{false};
  /** 这一帧里是否有位移送出。 */
  bool moved_{false};
  /** 这一段移动里送出的位移合计。 */
  double motionX_{0};
  double motionY_{0};
  /** 这一段移动开始前那一帧的 OAM；没有那一帧时 haveStart_ 为 false，这一段不判断。 */
  Oam startOam_{};
  bool haveStart_{false};
  /** 上一帧的 OAM；还没有帧时 haveLast_ 为 false。 */
  Oam lastOam_{};
  bool haveLast_{false};
  /** 最后一次送出位移之后过了几帧。 */
  unsigned quietFrames_{0};

  /** 已确认的光标精灵编号，-1 表示没有。 */
  int tracked_{-1};
  bool confirmed_{false};
  unsigned misses_{0};
  /** 还没认出光标时，连续找不到跟着走的精灵的移动段数。 */
  unsigned failedBursts_{0};
  bool visible_{false};
};

}  // namespace ember::logic::runtime
