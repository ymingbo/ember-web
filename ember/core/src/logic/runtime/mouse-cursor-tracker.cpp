/*
 * ------------------------------------------------------------------------
 * 名称：mouse-cursor-tracker.cpp
 * 说明：机器鼠标光标识别的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-02
 * 备注：OAM 每个精灵 4 字节：Y、图块、属性、X；Y 为 $EF 以上的精灵在屏幕之外，当作隐藏。
 * ------------------------------------------------------------------------
 */

#include "logic/runtime/mouse-cursor-tracker.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace ember::logic::runtime {

namespace {

constexpr std::size_t SPRITE_COUNT = MOUSE_CURSOR_OAM_SIZE / 4;
/** Y 不小于这个值的精灵不显示。 */
constexpr std::uint8_t HIDDEN_Y = 0xEF;
/** 位移误差里随位移大小增加的比例。 */
constexpr double TOLERANCE_RATIO = 0.05;

bool spriteVisible(std::span<const std::uint8_t> oam, std::size_t index) { return oam[index * 4] < HIDDEN_Y; }

double spriteX(std::span<const std::uint8_t> oam, std::size_t index) { return oam[index * 4 + 3]; }

double spriteY(std::span<const std::uint8_t> oam, std::size_t index) { return oam[index * 4]; }

/** 一个精灵的位移与鼠标位移的关系。 */
enum class Follow { NO, PARTIAL, EXACT };

/**
 * 精灵走了 (sx, sy)，鼠标位移是 (mx, my)：完全一致、同向且比例在范围里
 * （机器丢了鼠标包，或程序放大了位移），或没有关系。
 */
Follow classify(double sx, double sy, double mx, double my, double tolerance) {
  if (std::abs(sx - mx) <= tolerance && std::abs(sy - my) <= tolerance) return Follow::EXACT;
  if (sx == 0 && sy == 0) return Follow::NO;
  const auto axisFollows = [&](double shift, double motion) {
    const double size = std::abs(motion);
    if (size < MouseCursorTracker::MIN_AXIS_MOTION) return std::abs(shift) <= size * MouseCursorTracker::MAX_RATIO + tolerance;
    return shift * motion > 0 && std::abs(shift) >= size * MouseCursorTracker::MIN_RATIO && std::abs(shift) <= size * MouseCursorTracker::MAX_RATIO + tolerance;
  };
  return axisFollows(sx, mx) && axisFollows(sy, my) ? Follow::PARTIAL : Follow::NO;
}

}  // namespace

void MouseCursorTracker::reset() { *this = MouseCursorTracker(); }

void MouseCursorTracker::onMove(const contracts::hardware::MouseInput& move) {
  if (move.dx == 0 && move.dy == 0) return;
  noteMotion(move.dx, move.dy);
}

void MouseCursorTracker::noteMotion(double dx, double dy) {
  if (!moving_) {
    moving_ = true;
    motionX_ = 0;
    motionY_ = 0;
    startOam_ = lastOam_;
    haveStart_ = haveLast_;
  }
  motionX_ += dx;
  motionY_ += dy;
  moved_ = true;
}

void MouseCursorTracker::onFrame(std::span<const std::uint8_t> oam) {
  if (oam.size() < MOUSE_CURSOR_OAM_SIZE) return;
  if (moved_) {
    quietFrames_ = 0;
    moved_ = false;
  } else {
    ++quietFrames_;
  }
  if (moving_ && quietFrames_ >= SETTLE_FRAMES) {
    judgeMotion(oam);
    moving_ = false;
  }
  updateCursor(oam);
  std::copy_n(oam.begin(), MOUSE_CURSOR_OAM_SIZE, lastOam_.begin());
  haveLast_ = true;
}

void MouseCursorTracker::judgeMotion(std::span<const std::uint8_t> oam) {
  const double motionSize = std::max(std::abs(motionX_), std::abs(motionY_));
  if (!haveStart_ || motionSize < MIN_MOTION) return;
  const double tolerance = MATCH_TOLERANCE + TOLERANCE_RATIO * motionSize;
  const std::span<const std::uint8_t> start(startOam_);
  const auto shiftOf = [&](std::size_t index, double& sx, double& sy) {
    sx = spriteX(oam, index) - spriteX(start, index);
    sy = spriteY(oam, index) - spriteY(start, index);
  };

  if (confirmed_) {
    const auto index = static_cast<std::size_t>(tracked_);
    // 光标这段时间被程序藏起来，不算对不上。
    if (!spriteVisible(start, index) || !spriteVisible(oam, index)) return;
    double sx = 0;
    double sy = 0;
    shiftOf(index, sx, sy);
    // 光标被限制在范围里没有动，不算对不上。
    if (sx == 0 && sy == 0) return;
    if (classify(sx, sy, motionX_, motionY_, tolerance) != Follow::NO) {
      misses_ = 0;
      return;
    }
    if (++misses_ >= MAX_MISSES) {
      confirmed_ = false;
      tracked_ = -1;
      visible_ = false;
      misses_ = 0;
    }
    return;
  }

  std::vector<std::size_t> exact;
  std::vector<std::size_t> partial;
  for (std::size_t index = 0; index < SPRITE_COUNT; ++index) {
    if (!spriteVisible(start, index) || !spriteVisible(oam, index)) continue;
    double sx = 0;
    double sy = 0;
    shiftOf(index, sx, sy);
    const Follow follow = classify(sx, sy, motionX_, motionY_, tolerance);
    if (follow == Follow::EXACT) exact.push_back(index);
    else if (follow == Follow::PARTIAL) partial.push_back(index);
  }
  const std::vector<std::size_t>& found = exact.empty() ? partial : exact;
  if (found.empty() || found.size() > MAX_MATCHES) {
    if (failedBursts_ < MAX_FAILED_BURSTS) ++failedBursts_;
    return;
  }
  tracked_ = static_cast<int>(found.front());
  confirmed_ = true;
  misses_ = 0;
  failedBursts_ = 0;
}

void MouseCursorTracker::updateCursor(std::span<const std::uint8_t> oam) {
  if (!confirmed_ || tracked_ < 0) {
    visible_ = false;
    return;
  }
  visible_ = spriteVisible(oam, static_cast<std::size_t>(tracked_));
}

}  // namespace ember::logic::runtime
