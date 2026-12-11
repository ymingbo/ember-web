/*
 * ------------------------------------------------------------------------
 * 名称：mouse-cursor-tracker-test.cpp
 * 说明：机器鼠标光标识别的测试：认出光标，认出后看不到算丢失，连续几段移动都没有精灵跟着走算没有光标。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-02
 * 备注：用手写的 OAM 当帧数据，OAM 每个精灵 4 字节：Y、图块、属性、X。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "contracts/hardware/input-event.hpp"
#include "logic/runtime/mouse-cursor-tracker.hpp"

namespace ember::logic::runtime {
namespace {

using Oam = std::array<std::uint8_t, MOUSE_CURSOR_OAM_SIZE>;

/** 全部精灵都在屏幕之外的 OAM。 */
Oam emptyOam() {
  Oam oam{};
  for (std::size_t sprite = 0; sprite < oam.size() / 4; ++sprite) oam[sprite * 4] = 0xFF;
  return oam;
}

void place(Oam& oam, std::size_t sprite, int x, int y) {
  oam[sprite * 4] = static_cast<std::uint8_t>(y);
  oam[sprite * 4 + 3] = static_cast<std::uint8_t>(x);
}

contracts::hardware::MouseInput move(double dx, double dy) {
  contracts::hardware::MouseInput input;
  input.kind = contracts::hardware::MouseKind::Move;
  input.dx = dx;
  input.dy = dy;
  return input;
}

/** 先给一帧起点，送出位移，再给 SETTLE_FRAMES 帧终点，让一段移动完成判断。 */
void moveCursor(MouseCursorTracker& tracker, const Oam& before, const Oam& after, double dx, double dy) {
  tracker.onFrame(before);
  tracker.onMove(move(dx, dy));
  tracker.onFrame(after);
  for (unsigned frame = 0; frame < MouseCursorTracker::SETTLE_FRAMES; ++frame) tracker.onFrame(after);
}

/** 一个精灵在起点，鼠标往右移动 30 之后精灵没有任何变化：没有跟着走的精灵。 */
void moveWithoutFollower(MouseCursorTracker& tracker) {
  Oam still = emptyOam();
  place(still, 0, 100, 80);
  moveCursor(tracker, still, still, 30, 0);
}

TEST(MouseCursorTracker, NothingIsLostBeforeAnyMotion) {
  MouseCursorTracker tracker;
  tracker.onFrame(emptyOam());
  EXPECT_FALSE(tracker.cursorLost());
}

TEST(MouseCursorTracker, ASpriteThatFollowsTheMotionIsTheCursor) {
  MouseCursorTracker tracker;
  Oam before = emptyOam();
  Oam after = emptyOam();
  place(before, 0, 100, 80);
  place(after, 0, 130, 60);
  moveCursor(tracker, before, after, 30, -20);
  EXPECT_FALSE(tracker.cursorLost());
  tracker.onFrame(emptyOam());
  EXPECT_TRUE(tracker.cursorLost()) << "认出之后看不到了";
}

TEST(MouseCursorTracker, ACursorThatWalksOnlyPartOfTheMotionIsStillRecognised) {
  MouseCursorTracker tracker;
  Oam before = emptyOam();
  Oam after = emptyOam();
  place(before, 3, 100, 80);
  place(after, 3, 115, 70);
  moveCursor(tracker, before, after, 40, -25);
  moveWithoutFollower(tracker);
  moveWithoutFollower(tracker);
  tracker.onFrame(after);
  EXPECT_FALSE(tracker.cursorLost()) << "已经认出的光标，不会因为之后的移动没跟上就算没有光标";
  tracker.onFrame(emptyOam());
  EXPECT_TRUE(tracker.cursorLost());
}

TEST(MouseCursorTracker, TheCursorComesBackWhenItsSpriteIsShownAgain) {
  MouseCursorTracker tracker;
  Oam before = emptyOam();
  Oam after = emptyOam();
  place(before, 0, 100, 80);
  place(after, 0, 130, 80);
  moveCursor(tracker, before, after, 30, 0);
  tracker.onFrame(emptyOam());
  ASSERT_TRUE(tracker.cursorLost());
  tracker.onFrame(after);
  EXPECT_FALSE(tracker.cursorLost());
}

TEST(MouseCursorTracker, NoSpriteFollowingThreeMotionsInARowMeansThereIsNoCursor) {
  MouseCursorTracker tracker;
  moveWithoutFollower(tracker);
  moveWithoutFollower(tracker);
  EXPECT_FALSE(tracker.cursorLost()) << "两次对不上还不能确定";
  moveWithoutFollower(tracker);
  EXPECT_TRUE(tracker.cursorLost());
}

TEST(MouseCursorTracker, ACursorThatCrawlsAtAFewPercentOfASlowMotionIsStillTheCursor) {
  MouseCursorTracker tracker;
  Oam before = emptyOam();
  Oam after = emptyOam();
  place(before, 0, 150, 130);
  place(after, 0, 146, 126);
  // 慢移时机器只走位移的约 8%：鼠标 -48，精灵只走 4
  for (int round = 0; round < 3; ++round) moveCursor(tracker, before, after, -48, -48);
  EXPECT_FALSE(tracker.cursorLost());
}

TEST(MouseCursorTracker, ASpriteMovingTheOtherWayIsNotTheCursor) {
  MouseCursorTracker tracker;
  Oam before = emptyOam();
  Oam after = emptyOam();
  place(before, 0, 100, 80);
  place(after, 0, 70, 100);
  for (int round = 0; round < 3; ++round) moveCursor(tracker, before, after, 30, -20);
  EXPECT_TRUE(tracker.cursorLost());
}

TEST(MouseCursorTracker, ManySpritesMovingTogetherIsAScrollNotACursor) {
  MouseCursorTracker tracker;
  Oam before = emptyOam();
  Oam after = emptyOam();
  for (std::size_t sprite = 0; sprite < 20; ++sprite) {
    place(before, sprite, 10 + static_cast<int>(sprite) * 5, 50);
    place(after, sprite, 40 + static_cast<int>(sprite) * 5, 50);
  }
  for (int round = 0; round < 3; ++round) moveCursor(tracker, before, after, 30, 0);
  EXPECT_TRUE(tracker.cursorLost());
}

TEST(MouseCursorTracker, SmallMotionsAreNotJudged) {
  MouseCursorTracker tracker;
  Oam still = emptyOam();
  place(still, 0, 100, 80);
  for (int round = 0; round < 4; ++round) moveCursor(tracker, still, still, 20, 0);
  EXPECT_FALSE(tracker.cursorLost());
}

TEST(MouseCursorTracker, ReleasingTheMouseForgetsTheFailedMotions) {
  MouseCursorTracker tracker;
  moveWithoutFollower(tracker);
  moveWithoutFollower(tracker);
  moveWithoutFollower(tracker);
  ASSERT_TRUE(tracker.cursorLost());
  tracker.onLeave();
  EXPECT_FALSE(tracker.cursorLost()) << "程序可能已经换成有光标的，重新判断";
}

TEST(MouseCursorTracker, ReleasingTheMouseForgetsTheRecognisedCursorToo) {
  MouseCursorTracker tracker;
  Oam before = emptyOam();
  Oam after = emptyOam();
  place(before, 0, 100, 80);
  place(after, 0, 130, 80);
  moveCursor(tracker, before, after, 30, 0);
  // 程序换了画面，光标换成别的精灵，原来认出的那个看不到了
  Oam other = emptyOam();
  place(other, 56, 128, 128);
  tracker.onFrame(other);
  ASSERT_TRUE(tracker.cursorLost());
  tracker.onLeave();
  tracker.onFrame(other);
  EXPECT_FALSE(tracker.cursorLost()) << "释放之后重新捕获不能一开始就被当成没有光标";
}

TEST(MouseCursorTracker, ResetForgetsEverything) {
  MouseCursorTracker tracker;
  Oam before = emptyOam();
  Oam after = emptyOam();
  place(before, 0, 100, 80);
  place(after, 0, 130, 80);
  moveCursor(tracker, before, after, 30, 0);
  tracker.onFrame(emptyOam());
  ASSERT_TRUE(tracker.cursorLost());
  tracker.reset();
  tracker.onFrame(after);
  EXPECT_FALSE(tracker.cursorLost());
}

}  // namespace
}  // namespace ember::logic::runtime
