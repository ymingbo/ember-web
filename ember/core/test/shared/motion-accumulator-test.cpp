/*
 * ------------------------------------------------------------------------
 * 名称：motion-accumulator-test.cpp
 * 说明：鼠标位移累积器的测试：累加、按范围取走一份、取不完的留到下一次、清空。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include "shared/motion/motion-accumulator.hpp"

namespace {

using ember::shared::Motion;
using ember::shared::MotionAccumulator;

TEST(MotionAccumulator, TakesWhatFitsAndKeepsTheRestForNextTime) {
  MotionAccumulator motion;
  motion.add(100, -20);
  motion.add(100, -200);
  const Motion first = motion.take(-128, 127);
  EXPECT_EQ(first.dx, 127);
  EXPECT_EQ(first.dy, -128);
  const Motion second = motion.take(-128, 127);
  EXPECT_EQ(second.dx, 73);
  EXPECT_EQ(second.dy, -92);
  const Motion third = motion.take(-128, 127);
  EXPECT_EQ(third.dx, 0);
  EXPECT_EQ(third.dy, 0);
}

TEST(MotionAccumulator, ClearDropsEverythingNotTakenYet) {
  MotionAccumulator motion;
  motion.add(5, 6);
  motion.clear();
  EXPECT_EQ(motion.x(), 0);
  EXPECT_EQ(motion.y(), 0);
}

}  /* namespace */
