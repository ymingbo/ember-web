/*
 * ------------------------------------------------------------------------
 * 名称：tms-synth-test.cpp
 * 说明：TMS5220 式合成器的测试：静音、浊音与清音的输出、
 *       插值被抑制时只在最后一个周期到达目标、输出的确定性。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：目标参数用芯片自己的单位：能量 0-114，音高 0-159，K 为 10 位有符号数。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <vector>

#include "logic/hardware/speech-lpc/tms-synth.hpp"

namespace {

using ember::logic::hardware::TmsSynth;

/** 一个浊音帧：能量 63，音高 40，K 取一组中间值。 */
TmsSynth::Target voiced() {
  TmsSynth::Target target;
  target.energy = 63;
  target.pitch = 40;
  target.k = {-300, 200, -100, 150, -50, 60, -40, 30, -20, 10};
  return target;
}

/** 合成一帧，返回全部采样。 */
std::vector<int> frame(TmsSynth& synth, const TmsSynth::Target& target) {
  synth.beginFrame(target);
  std::vector<int> samples;
  for (unsigned index = 0; index < TmsSynth::SAMPLES_PER_FRAME; ++index) samples.push_back(synth.sample());
  return samples;
}

int peak(const std::vector<int>& samples) {
  int result = 0;
  for (const int sample : samples) result = std::max(result, std::abs(sample));
  return result;
}

TEST(TmsSynth, ASilentFrameAfterResetStaysSilent) {
  TmsSynth synth;
  synth.reset();
  EXPECT_EQ(peak(frame(synth, TmsSynth::Target{})), 0);
}

TEST(TmsSynth, VoicedFramesMakeSoundWithinFullScale) {
  TmsSynth synth;
  synth.reset();
  const std::vector<int> first = frame(synth, voiced());
  const std::vector<int> second = frame(synth, voiced());
  EXPECT_GT(peak(second), 0);
  EXPECT_LE(peak(first), TmsSynth::FULL_SCALE);
  EXPECT_LE(peak(second), TmsSynth::FULL_SCALE);
}

TEST(TmsSynth, LeavingSilenceHoldsTheParametersUntilTheLastPeriod) {
  TmsSynth synth;
  synth.reset();
  const std::vector<int> samples = frame(synth, voiced());
  const unsigned lastPeriod = TmsSynth::SAMPLES_PER_FRAME - TmsSynth::SAMPLES_PER_FRAME / TmsSynth::PERIODS_PER_FRAME;
  const std::vector<int> early(samples.begin(), samples.begin() + lastPeriod);
  EXPECT_EQ(peak(early), 0) << "由静音转出时插值被抑制，能量在最后一个周期才到";
}

TEST(TmsSynth, UnvoicedFramesUseNoiseExcitation) {
  TmsSynth synth;
  synth.reset();
  TmsSynth::Target target = voiced();
  target.pitch = 0;
  frame(synth, target);
  EXPECT_GT(peak(frame(synth, target)), 0) << "清音帧也有声音";
}

TEST(TmsSynth, TheSameFramesAlwaysGiveTheSameSamples) {
  TmsSynth first;
  TmsSynth second;
  first.reset();
  second.reset();
  for (int index = 0; index < 3; ++index) EXPECT_EQ(frame(first, voiced()), frame(second, voiced()));
}

}  /* namespace */
