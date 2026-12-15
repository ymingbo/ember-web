/*
 * ------------------------------------------------------------------------
 * 名称：tape-deck-test.cpp
 * 说明：磁带机的测试：数据线的施密特比较与取反、直流偏置的滤除、比较器的自适应门限、播放的时间、停止后继续、边沿事件的时刻与间隔、磁带放完与重播、立体声与单声道磁带的声音、录音的采样（数据线、机器的声音、从指定位置开始）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：主时钟取 96,000,000 Hz，每个磁带采样（96 kHz）正好 1000 个主时钟周期，帧号与时间互相换算没有误差；用内存里的假来源与假去向。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/tape-deck/tape-deck.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::TapeDeck;

constexpr double MASTER_HZ = 96'000'000.0;
/** 一个磁带采样的主时钟周期数。 */
constexpr hw::MasterTime FRAME_TICKS = 1000;

/** 内存里的磁带：每帧 (左, 右)。 */
class FakeSource final : public hw::TapeSource {
 public:
  FakeSource(std::vector<std::pair<std::int16_t, std::int16_t>> frames, bool stereoTape) : frames_(std::move(frames)), stereo_(stereoTape) {}

  std::size_t read(std::int16_t* interleaved, std::size_t frames) override {
    std::size_t count = 0;
    while (count < frames && cursor_ < frames_.size()) {
      interleaved[count * 2] = frames_[cursor_].first;
      interleaved[count * 2 + 1] = frames_[cursor_].second;
      ++count;
      ++cursor_;
    }
    return count;
  }
  void rewind() override {
    cursor_ = 0;
    ++rewinds;
  }
  [[nodiscard]] double durationSeconds() const override { return static_cast<double>(frames_.size()) / SAMPLE_RATE; }
  [[nodiscard]] bool stereo() const override { return stereo_; }

  int rewinds{0};

 private:
  std::vector<std::pair<std::int16_t, std::int16_t>> frames_;
  bool stereo_;
  std::size_t cursor_{0};
};

/** 收集录音的去向。 */
struct FakeSink final : hw::TapeSink {
  explicit FakeSink(std::vector<std::int16_t>* target, bool* finishedFlag) : samples(target), finished(finishedFlag) {}
  void write(const std::int16_t* data, std::size_t count) override { samples->insert(samples->end(), data, data + count); }
  void finish() override { *finished = true; }
  std::vector<std::int16_t>* samples;
  bool* finished;
};

/** 数据线（右声道）：前 low 帧为 value 的负值，之后 high 帧为正值，依次交替。 */
std::vector<std::pair<std::int16_t, std::int16_t>> squareWave(const std::vector<std::size_t>& runs, std::int16_t amplitude = 10000, std::int16_t left = 0) {
  std::vector<std::pair<std::int16_t, std::int16_t>> frames;
  bool high = false;
  for (const std::size_t run : runs) {
    for (std::size_t index = 0; index < run; ++index) frames.emplace_back(left, high ? amplitude : static_cast<std::int16_t>(-amplitude));
    high = !high;
  }
  return frames;
}

struct DeckBench {
  DeckBench() : deck(scheduler, MASTER_HZ) {}
  void advanceFrames(std::int64_t frames) { scheduler.advance(frames * FRAME_TICKS); }
  MasterScheduler scheduler;
  TapeDeck deck;
};

TEST(TapeDeck, StartsEmptyAndStopped) {
  DeckBench bench;
  EXPECT_FALSE(bench.deck.loaded());
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  EXPECT_EQ(bench.deck.positionSeconds(), 0.0);
  bench.deck.play();
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped) << "没有磁带不能播放";
}

TEST(TapeDeck, TheDataLineFollowsTheRightChannelOnlyWhilePlaying) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({100, 100, 100}), false), "data.wav");
  EXPECT_TRUE(bench.deck.loaded());
  EXPECT_EQ(bench.deck.name(), "data.wav");
  EXPECT_FALSE(bench.deck.level());
  bench.advanceFrames(150);
  EXPECT_FALSE(bench.deck.level()) << "还没有播放，信号线不动";
  bench.deck.play();
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Playing);
  bench.advanceFrames(50);
  EXPECT_FALSE(bench.deck.level()) << "第 50 帧还在低电平";
  bench.advanceFrames(51);
  EXPECT_TRUE(bench.deck.level()) << "第 101 帧翻成高电平";
  bench.advanceFrames(100);
  EXPECT_FALSE(bench.deck.level()) << "第 201 帧翻回低电平";
}

TEST(TapeDeck, TheComparatorHoldsTheValueBetweenItsThresholds) {
  DeckBench bench;
  // -10000 -> 1000（在两个门限之间） -> 10000 -> 1000 -> -10000
  std::vector<std::pair<std::int16_t, std::int16_t>> frames;
  for (const std::int16_t value : {std::int16_t{-10000}, std::int16_t{1000}, std::int16_t{10000}, std::int16_t{1000}, std::int16_t{-10000}}) {
    for (int index = 0; index < 10; ++index) frames.emplace_back(0, value);
  }
  bench.deck.load(std::make_unique<FakeSource>(frames, false), "t");
  bench.deck.play();
  bench.advanceFrames(15);
  EXPECT_FALSE(bench.deck.level()) << "低电平后进入门限之间，保持低";
  bench.advanceFrames(10);
  EXPECT_TRUE(bench.deck.level());
  bench.advanceFrames(10);
  EXPECT_TRUE(bench.deck.level()) << "高电平后进入门限之间，保持高";
  bench.advanceFrames(10);
  EXPECT_FALSE(bench.deck.level());
}

TEST(TapeDeck, TheComparatorCanInvertTheLevel) {
  DeckBench bench;
  bench.deck.setComparator(hw::TapeComparator{-999, -999, true});
  bench.deck.load(std::make_unique<FakeSource>(squareWave({10, 10}), false), "t");
  EXPECT_FALSE(bench.deck.level()) << "没有放磁带时按静音（采样 0，高于门限）算，取反后为低";
  bench.deck.play();
  bench.advanceFrames(1);
  EXPECT_TRUE(bench.deck.level()) << "低采样经取反是高";
  bench.advanceFrames(10);
  EXPECT_FALSE(bench.deck.level()) << "高采样经取反是低";
}

TEST(TapeDeck, TheLineFlipsBetweenTwoSamplesWhereTheSignalCrossesTheThreshold) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({10, 10}), false), "t");
  bench.deck.play();
  // 低采样在第 9 帧、高采样在第 10 帧，门限 3072 在两者之间约 0.65 处，即第 9.65 帧；不是第 10 帧整点
  bench.scheduler.advance(9600);
  EXPECT_FALSE(bench.deck.level()) << "第 9.6 帧还没有跨过门限";
  bench.scheduler.advance(200);
  EXPECT_TRUE(bench.deck.level()) << "第 9.8 帧已经跨过门限，不必等到第 10 帧";
}

TEST(TapeDeck, ADirectCurrentOffsetInTheRecordingDoesNotStretchOneHalfOfEachCycle) {
  // 数字化的磁带常带着直流偏置：正弦周期 100 帧、幅度 10000、整体抬高 4000，不隔直时高半周与低半周差出一大截。
  std::vector<std::pair<std::int16_t, std::int16_t>> frames;
  for (int index = 0; index < 80000; ++index) {
    const double phase = 2.0 * 3.14159265358979323846 * static_cast<double>(index) / 100.0;
    frames.emplace_back(0, static_cast<std::int16_t>(4000.0 + 10000.0 * std::sin(phase)));
  }
  DeckBench bench;
  std::vector<std::uint32_t> spacings;
  bench.deck.setEdgeListener([&](bool, std::uint32_t units) { spacings.push_back(units / TapeDeck::OVERSAMPLE); });
  bench.deck.load(std::make_unique<FakeSource>(frames, false), "t");
  bench.deck.play();
  bench.advanceFrames(80000);
  ASSERT_GT(spacings.size(), 1500U);
  // 偏置被滤掉后每个半周期都是 50 帧左右；跳过开头约 0.5 秒的滤波过渡（第 1000 个半周期以后）。
  for (std::size_t index = 1000; index < spacings.size(); ++index) EXPECT_NEAR(static_cast<double>(spacings[index]), 50.0, 2.0) << "第 " << index << " 个半周期";
}

TEST(TapeDeck, TheAdaptiveComparatorKeepsFindingEdgesWhenTheRecordingFades) {
  // 3 kHz 方波（半周期 16 帧）：0.2 秒幅度 10000，0.3 秒幅度 600（掉幅），再 0.2 秒幅度 10000；每个半周期一个边沿。
  std::vector<std::pair<std::int16_t, std::int16_t>> frames;
  for (int index = 0; index < 67200; ++index) {
    const bool weak = index >= 19200 && index < 48000;
    const std::int16_t amplitude = weak ? 600 : 10000;
    frames.emplace_back(0, (index / 16) % 2 == 0 ? static_cast<std::int16_t>(-amplitude) : amplitude);
  }
  // 返回掉幅的那 0.3 秒里数到的边沿数
  const auto edgesInTheWeakPart = [&](const hw::TapeComparator& comparator) {
    DeckBench bench;
    std::size_t edges = 0;
    bench.deck.setComparator(comparator);
    bench.deck.setEdgeListener([&](bool, std::uint32_t) { ++edges; });
    bench.deck.load(std::make_unique<FakeSource>(frames, false), "t");
    bench.deck.play();
    bench.advanceFrames(19200);
    const std::size_t before = edges;
    bench.advanceFrames(28800);
    return edges - before;
  };
  EXPECT_LT(edgesInTheWeakPart(hw::TapeComparator{-1000, -999, false, 0}), 100U) << "固定门限 -1000：幅度只有 600 的波形到不了门限，边沿丢光";
  EXPECT_GT(edgesInTheWeakPart(hw::TapeComparator{-1000, -999, false, 20}), 1400U) << "自适应门限跟着幅度走，掉幅的那一段（共 1800 个半周期）里除开适应的几十毫秒，边沿都在";
}

TEST(TapeDeck, TheAdaptiveComparatorDoesNotChangeTheEdgesOfAStrongSteadySignal) {
  // 幅度 10000 的 3 kHz 方波放 0.5 秒：固定门限与自适应门限数到的边沿一样多。
  std::vector<std::pair<std::int16_t, std::int16_t>> frames;
  for (int index = 0; index < 48000; ++index) frames.emplace_back(0, (index / 16) % 2 == 0 ? std::int16_t{-10000} : std::int16_t{10000});
  const auto countEdges = [&](const hw::TapeComparator& comparator) {
    DeckBench bench;
    std::size_t edges = 0;
    bench.deck.setComparator(comparator);
    bench.deck.setEdgeListener([&](bool, std::uint32_t) { ++edges; });
    bench.deck.load(std::make_unique<FakeSource>(frames, false), "t");
    bench.deck.play();
    bench.advanceFrames(48000);
    return edges;
  };
  EXPECT_NEAR(static_cast<double>(countEdges(hw::TapeComparator{-1000, -999, false, 20})), static_cast<double>(countEdges(hw::TapeComparator{-1000, -999, false, 0})), 3.0);
}

TEST(TapeDeck, StoppingKeepsThePositionAndPlayResumesFromThere) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({100, 100, 100}), false), "t");
  bench.deck.play();
  bench.advanceFrames(150);
  EXPECT_TRUE(bench.deck.level());
  bench.deck.stop();
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  const double stopped = bench.deck.positionSeconds();
  EXPECT_NEAR(stopped, 151.0 / 96000.0, 2.0 / 96000.0);
  bench.advanceFrames(500);
  EXPECT_NEAR(bench.deck.positionSeconds(), stopped, 1e-9) << "停止后位置不动";
  bench.deck.play();
  bench.advanceFrames(60);
  EXPECT_FALSE(bench.deck.level()) << "继续播放：第 201 帧翻回低电平";
}

TEST(TapeDeck, EdgeNotificationsComeAtTheTimeOfTheEdgeWithTheSpacingInEighthsOfASample) {
  DeckBench bench;
  std::vector<std::pair<bool, std::uint32_t>> edges;
  bench.deck.setEdgeListener([&](bool level, std::uint32_t units) { edges.emplace_back(level, units); });
  bench.deck.load(std::make_unique<FakeSource>(squareWave({100, 200, 300, 50}), false), "t");
  bench.deck.play();
  bench.advanceFrames(99);
  EXPECT_TRUE(edges.empty());
  bench.advanceFrames(1);
  ASSERT_EQ(edges.size(), 1U);
  // 从 -10000 跳到 10000，第 99 与 100 个采样之间跨过门限 3072 在 0.65 处，第一个高的内部帧是 99 个采样再加 6/8
  EXPECT_EQ(edges[0], std::make_pair(true, 99U * 8 + 6));
  bench.advanceFrames(200);
  ASSERT_EQ(edges.size(), 2U);
  EXPECT_EQ(edges[1], std::make_pair(false, 200U * 8));
  bench.advanceFrames(300);
  ASSERT_EQ(edges.size(), 3U);
  EXPECT_EQ(edges[2], std::make_pair(true, 300U * 8));
  bench.advanceFrames(100);
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped) << "放完自动停止";
  EXPECT_EQ(edges.size(), 3U) << "最后一段高电平一直到磁带结束，没有新的翻转";
}

TEST(TapeDeck, ALongSilenceIsScannedInSteps) {
  DeckBench bench;
  std::vector<std::pair<bool, std::uint32_t>> edges;
  bench.deck.setEdgeListener([&](bool level, std::uint32_t units) { edges.emplace_back(level, units); });
  bench.deck.load(std::make_unique<FakeSource>(squareWave({250000, 10}), false), "t");
  bench.deck.play();
  bench.advanceFrames(249999);
  EXPECT_TRUE(edges.empty());
  bench.advanceFrames(1);
  ASSERT_EQ(edges.size(), 1U);
  // 翻转时刻按相邻采样之间的线性插值定，不在采样格上：隔直后的跳变从 0 左右到 20000，跨过门限 3072 在 0.15 处，即第 249999 个采样再加 2/8
  EXPECT_EQ(edges[0], std::make_pair(true, 249999U * 8 + 2));
}

TEST(TapeDeck, ThePositionAndTheEndOfTheTape) {
  DeckBench bench;
  auto source = std::make_unique<FakeSource>(squareWave({96000, 96000}), false);
  FakeSource* raw = source.get();
  bench.deck.load(std::move(source), "two-seconds");
  EXPECT_NEAR(bench.deck.durationSeconds(), 2.0, 1e-9);
  bench.deck.play();
  bench.advanceFrames(48000);
  EXPECT_NEAR(bench.deck.positionSeconds(), 0.5, 1e-3);
  bench.advanceFrames(200000);
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped) << "放完后自动停止";
  EXPECT_NEAR(bench.deck.positionSeconds(), 2.0, 1e-9);
  bench.deck.play();
  EXPECT_EQ(raw->rewinds, 1) << "放完后再播放，从头开始";
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Playing);
  bench.advanceFrames(1000);
  EXPECT_NEAR(bench.deck.positionSeconds(), 1000.0 / 96000.0, 2.0 / 96000.0);
}

TEST(TapeDeck, SeekingWhileStoppedMovesThePositionAndPlayStartsThere) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({96000, 96000, 96000}), false), "t");
  bench.deck.seek(1.5);
  EXPECT_NEAR(bench.deck.positionSeconds(), 1.5, 1e-6);
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  bench.deck.play();
  bench.advanceFrames(10);
  EXPECT_TRUE(bench.deck.level()) << "1.5 秒处在第二段（96000 到 192000 帧）的高电平里";
  bench.advanceFrames(48000);
  EXPECT_FALSE(bench.deck.level()) << "第二段在 192000 帧结束，之后是低电平的第三段";
  EXPECT_NEAR(bench.deck.positionSeconds(), 1.5 + 48010.0 / 96000.0, 2.0 / 96000.0);
}

TEST(TapeDeck, SeekingWhilePlayingContinuesFromTheNewPositionAndReschedulesTheEdges) {
  DeckBench bench;
  std::vector<std::pair<bool, std::uint32_t>> edges;
  bench.deck.setEdgeListener([&](bool level, std::uint32_t units) { edges.emplace_back(level, units); });
  bench.deck.load(std::make_unique<FakeSource>(squareWave({1000, 1000, 1000, 1000, 1000}), false), "t");
  bench.deck.play();
  bench.advanceFrames(100);
  bench.deck.seek(3500.0 / 96000.0);  // 第四段（3000 到 4000 帧）的中间，高电平
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Playing);
  EXPECT_NEAR(bench.deck.positionSeconds(), 3500.0 / 96000.0, 2.0 / 96000.0);
  bench.advanceFrames(1);
  ASSERT_EQ(edges.size(), 1U) << "定位处的第一个采样是高电平，数据线从静音状态翻起，在定位的时刻通知一次";
  EXPECT_EQ(edges[0], std::make_pair(true, 0U));
  bench.advanceFrames(498);
  EXPECT_EQ(edges.size(), 1U) << "定位处在高电平中间，到第 4000 帧才再翻转";
  bench.advanceFrames(1);
  ASSERT_EQ(edges.size(), 2U);
  EXPECT_EQ(edges[1], std::make_pair(false, 3997U)) << "第 3999 与 4000 个采样之间跨过低门限，距定位处约 499.6 个采样";
}

TEST(TapeDeck, SeekingClampsToTheTapeAndIgnoresRecordingAndEmptyDecks) {
  DeckBench bench;
  bench.deck.seek(5.0);
  EXPECT_EQ(bench.deck.positionSeconds(), 0.0) << "没有磁带时没有效果";
  bench.deck.load(std::make_unique<FakeSource>(squareWave({96000, 96000}), false), "t");
  bench.deck.seek(10.0);
  EXPECT_NEAR(bench.deck.positionSeconds(), 2.0, 1e-6) << "超过总时长按总时长";
  bench.deck.seek(-3.0);
  EXPECT_EQ(bench.deck.positionSeconds(), 0.0) << "小于 0 按 0";
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.record(std::make_unique<FakeSink>(&samples, &finished), "out.wav");
  bench.advanceFrames(960);
  bench.deck.seek(1.0);
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Recording);
  EXPECT_NEAR(bench.deck.positionSeconds(), 960.0 / 96000.0, 1e-4) << "录音时不能定位";
}

TEST(TapeDeck, SeekingWorksWithoutAHostAndAfterTheTapeEnded) {
  TapeDeck deck;
  deck.load(std::make_unique<FakeSource>(squareWave({96000, 96000}), false), "t");
  EXPECT_FALSE(deck.connected());
  deck.seek(1.0);
  EXPECT_NEAR(deck.positionSeconds(), 1.0, 1e-6) << "没有接上主机也能定位";
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({100, 100}), false), "t");
  bench.deck.play();
  bench.advanceFrames(1000);
  ASSERT_EQ(bench.deck.mode(), hw::TapeMode::Stopped) << "放完自动停止";
  bench.deck.seek(0.0);
  bench.deck.play();
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Playing) << "放完后定位到开头，可以再播放";
}

TEST(TapeDeck, AStereoTapePlaysItsLeftChannelThroughTheMachineAudio) {
  DeckBench bench;
  bench.deck.setAudioRate(48000);
  bench.deck.load(std::make_unique<FakeSource>(squareWave({96000}, 10000, 16384), true), "stereo");
  bench.deck.play();
  bench.advanceFrames(9600);  // 0.1 秒
  std::vector<float> mix(4000, 0.25F);
  bench.deck.mixAudio(mix);
  EXPECT_NEAR(mix[100], 0.25F + 0.5F * 0.8F, 1e-3F) << "左声道 16384 是半幅，乘 0.8 加到原有的声音上";
  EXPECT_NEAR(mix[3999], 0.25F + 0.5F * 0.8F, 1e-3F);
}

TEST(TapeDeck, AMonoTapePlaysItsOnlyChannelThroughTheMachineAudioToo) {
  DeckBench bench;
  bench.deck.setAudioRate(48000);
  // 单声道磁带解码后左右声道相同
  bench.deck.load(std::make_unique<FakeSource>(std::vector<std::pair<std::int16_t, std::int16_t>>(96000, {16384, 16384}), false), "mono");
  bench.deck.play();
  bench.advanceFrames(9600);
  std::vector<float> mix(4000, 0.25F);
  bench.deck.mixAudio(mix);
  EXPECT_NEAR(mix[100], 0.25F + 0.5F * 0.8F, 1e-3F) << "单声道磁带的声音也经机器播放";
  EXPECT_NEAR(mix[3999], 0.25F + 0.5F * 0.8F, 1e-3F);
}

TEST(TapeDeck, RecordingTurnsTheDrivenLineIntoASquareWaveAt32Kilohertz) {
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.record(std::make_unique<FakeSink>(&samples, &finished), "out.wav");
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Recording);
  EXPECT_TRUE(bench.deck.loaded());
  bench.advanceFrames(3000);  // 31.25 毫秒 = 1000 个 32 kHz 采样，线保持低
  bench.deck.drive(true);
  bench.advanceFrames(3000);
  bench.deck.drive(false);
  bench.advanceFrames(1500);
  EXPECT_NEAR(bench.deck.positionSeconds(), 7500.0 / 96000.0, 1e-9);
  bench.deck.stop();
  EXPECT_TRUE(finished);
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  EXPECT_FALSE(bench.deck.loaded());
  ASSERT_EQ(samples.size(), 2500U);
  EXPECT_EQ(samples.front(), 0) << "主机还没有拉高过数据线，数据线不叠加";
  EXPECT_EQ(samples[999], 0);
  EXPECT_EQ(samples[1000], TapeDeck::RECORD_AMPLITUDE);
  EXPECT_EQ(samples[1999], TapeDeck::RECORD_AMPLITUDE);
  EXPECT_EQ(samples[2000], -TapeDeck::RECORD_AMPLITUDE);
  EXPECT_EQ(samples.back(), -TapeDeck::RECORD_AMPLITUDE);
}

TEST(TapeDeck, RecordingKeepsTheMachineSoundAndALineThatIsNeverRaisedAddsNothing) {
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.record(std::make_unique<FakeSink>(&samples, &finished), "out.wav");
  bench.deck.drive(false);  // 游戏每次写手柄口都会把它拉低
  bench.advanceFrames(3000);  // 1000 个 32 kHz 采样
  std::vector<float> machine(1500, 0.5F);  // 同一段时间的 48 kHz 机器声音
  bench.deck.mixAudio(machine);
  bench.deck.stop();
  ASSERT_EQ(samples.size(), 1000U);
  EXPECT_NEAR(samples.front(), 16384, 1);
  EXPECT_NEAR(samples.back(), 16384, 1);
}

TEST(TapeDeck, RecordingAddsTheMachineSoundToTheRaisedLineAndClips) {
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.record(std::make_unique<FakeSink>(&samples, &finished), "out.wav");
  bench.deck.drive(true);
  bench.advanceFrames(3000);
  std::vector<float> machine(1500, 0.5F);
  bench.deck.mixAudio(machine);
  bench.deck.drive(false);
  bench.advanceFrames(3000);
  std::vector<float> quiet(1500, -0.25F);
  bench.deck.mixAudio(quiet);
  bench.deck.stop();
  ASSERT_EQ(samples.size(), 2000U);
  EXPECT_EQ(samples[10], 32767) << "20000 加 16384 超过 16 位，裁在满幅";
  EXPECT_NEAR(samples[1990], -TapeDeck::RECORD_AMPLITUDE - 8192, 2) << "线为低时同样叠加";
}

TEST(TapeDeck, ARecordingThatStartsAtAPositionCountsFromIt) {
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.record(std::make_unique<FakeSink>(&samples, &finished), "out.wav", 2.0);
  EXPECT_NEAR(bench.deck.positionSeconds(), 2.0, 1e-9);
  bench.advanceFrames(9600);
  EXPECT_NEAR(bench.deck.positionSeconds(), 2.1, 1e-6) << "从开始处计录了多久";
  bench.deck.stop();
  EXPECT_EQ(samples.size(), 3200U) << "去向只收到新录的内容，保留前后原有内容是去向的事";
}

TEST(TapeDeck, LoadingATapeStopsAndReplacesTheCurrentOne) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({1000}), false), "first");
  bench.deck.play();
  bench.advanceFrames(10);
  bench.deck.load(std::make_unique<FakeSource>(squareWave({1000}), false), "second");
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  EXPECT_EQ(bench.deck.name(), "second");
  EXPECT_EQ(bench.deck.positionSeconds(), 0.0);
  bench.deck.eject();
  EXPECT_FALSE(bench.deck.loaded());
}

TEST(TapeDeck, ADeckThatIsNotBoundTakesAndReleasesTapesButCannotPlayOrRecord) {
  TapeDeck deck;
  EXPECT_FALSE(deck.connected());
  deck.load(std::make_unique<FakeSource>(squareWave({1000}), false), "tape");
  EXPECT_TRUE(deck.loaded());
  deck.play();
  EXPECT_EQ(deck.mode(), hw::TapeMode::Stopped) << "没有接上主机不能播放";
  std::vector<std::int16_t> samples;
  bool finished = false;
  deck.record(std::make_unique<FakeSink>(&samples, &finished), "rec");
  EXPECT_EQ(deck.mode(), hw::TapeMode::Stopped) << "没有接上主机不能录音";
  EXPECT_EQ(deck.name(), "tape") << "录音没有开始，原来的磁带还在";
  deck.eject();
  EXPECT_FALSE(deck.loaded());
}

TEST(TapeDeck, UnbindingStopsTheTapeAndKeepsItWithItsPosition) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({1000}), false), "tape");
  bench.deck.play();
  bench.advanceFrames(100);
  bench.deck.unbind();
  EXPECT_FALSE(bench.deck.connected());
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  EXPECT_TRUE(bench.deck.loaded());
  EXPECT_NEAR(bench.deck.positionSeconds(), 101.0 / 96000.0, 2.0 / 96000.0);
  const double unbound = bench.deck.positionSeconds();
  MasterScheduler other;
  bench.deck.bind(other, MASTER_HZ);
  EXPECT_TRUE(bench.deck.connected());
  bench.deck.play();
  other.advance(50 * FRAME_TICKS);
  EXPECT_NEAR(bench.deck.positionSeconds(), unbound + 50.0 / 96000.0, 2.0 / 96000.0) << "接上另一台主机后从原来的位置继续";
}

TEST(TapeDeck, UnbindingFinishesARecordingAndOnlyTheBoundSchedulerCanUnbind) {
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.record(std::make_unique<FakeSink>(&samples, &finished), "rec");
  MasterScheduler other;
  bench.deck.unbind(other);
  EXPECT_TRUE(bench.deck.connected()) << "不是绑定的调度器，没有效果";
  bench.deck.unbind(bench.scheduler);
  EXPECT_TRUE(finished);
  EXPECT_FALSE(bench.deck.connected());
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
}

/** 实时输入的来源：一直有数据的方波。 */
std::unique_ptr<hw::TapeSource> liveSource() { return std::make_unique<FakeSource>(squareWave(std::vector<std::size_t>(40, 100)), false); }

TEST(TapeDeckLive, StoppingTheVirtualDeckStopsPlaybackKeepsTheTapeAndDoesNothingWhileLiveInputIsOpen) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({100, 100}), false), "a.wav");
  bench.deck.play();
  bench.advanceFrames(10);
  bench.deck.stopVirtual();
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  EXPECT_TRUE(bench.deck.loaded());
  EXPECT_EQ(bench.deck.name(), "a.wav");
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.record(std::make_unique<FakeSink>(&samples, &finished), "rec");
  bench.deck.stopVirtual();
  EXPECT_TRUE(finished) << "录音先写完";
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  bench.deck.setLiveInput([] { return liveSource(); }, "线路输入");
  bench.deck.stopVirtual();
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Playing) << "实时输入打开时没有效果";
}

TEST(TapeDeckLive, LiveInputTakesTheDeckOverAndPutsTheLoadedTapeBackWhenItEnds) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({100, 100}), false), "a.wav");
  bench.deck.setLiveInput([] { return liveSource(); }, "线路输入");
  EXPECT_TRUE(bench.deck.liveInputConfigured());
  EXPECT_TRUE(bench.deck.liveInputActive());
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Playing) << "实时输入始终在监听";
  EXPECT_EQ(bench.deck.name(), "线路输入");
  bench.deck.setLiveInput({}, {});
  EXPECT_FALSE(bench.deck.liveInputConfigured());
  EXPECT_FALSE(bench.deck.liveInputActive());
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
  EXPECT_TRUE(bench.deck.loaded());
  EXPECT_EQ(bench.deck.name(), "a.wav") << "原来的磁带原样放回";
}

TEST(TapeDeckLive, TheDataLineFollowsTheLiveInput) {
  DeckBench bench;
  bench.deck.setLiveInput([] { return liveSource(); }, "线路输入");
  bench.advanceFrames(50);
  EXPECT_FALSE(bench.deck.level());
  bench.advanceFrames(51);
  EXPECT_TRUE(bench.deck.level()) << "第 101 帧翻成高电平，与播放磁带文件一样";
  bench.advanceFrames(100);
  EXPECT_FALSE(bench.deck.level());
}

TEST(TapeDeckLive, TheLiveTapeSoundIsNotPlayedAgainThroughTheMachine) {
  const auto stereoSource = [] { return std::make_unique<FakeSource>(squareWave({96000}, 10000, 16384), true); };
  DeckBench bench;
  bench.deck.setAudioRate(48000);
  bench.deck.setLiveInput(stereoSource, "桌面声音");
  bench.advanceFrames(9600);
  std::vector<float> mix(4000, 0.25F);
  bench.deck.mixAudio(mix);
  EXPECT_NEAR(mix[100], 0.25F, 1e-6F) << "实时输入的声音电脑里本来就能听到，机器只放自己的声音";
  EXPECT_NEAR(mix[3999], 0.25F, 1e-6F);

  bench.deck.setLiveInput({}, {});
  bench.deck.load(std::make_unique<FakeSource>(squareWave({96000}, 10000, 16384), true), "stereo");
  bench.deck.play();
  bench.advanceFrames(9600);
  std::vector<float> virtualMix(4000, 0.25F);
  bench.deck.mixAudio(virtualMix);
  EXPECT_NEAR(virtualMix[100], 0.25F + 0.5F * 0.8F, 1e-3F) << "虚拟磁带照常经机器出声";
}

TEST(TapeDeckLive, RecordingTheLiveInputWritesEveryFrameTheDeckReadsAndFinishesWhenTheInputCloses) {
  struct Capture final : hw::TapeCaptureSink {
    Capture(std::vector<std::int16_t>* data, bool* done) : samples(data), finished(done) {}
    void write(const std::int16_t* interleaved, std::size_t frames) override { samples->insert(samples->end(), interleaved, interleaved + frames * 2); }
    void finish() override { *finished = true; }
    std::vector<std::int16_t>* samples;
    bool* finished;
  };
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  EXPECT_FALSE(bench.deck.startLiveRecording(std::make_unique<Capture>(&samples, &finished))) << "实时输入没有打开时不能录";
  bench.deck.setLiveInput([] { return std::make_unique<FakeSource>(squareWave(std::vector<std::size_t>(1000, 100)), false); }, "线路输入");
  ASSERT_TRUE(bench.deck.startLiveRecording(std::make_unique<Capture>(&samples, &finished)));
  EXPECT_TRUE(bench.deck.liveRecording());
  bool second = false;
  EXPECT_FALSE(bench.deck.startLiveRecording(std::make_unique<Capture>(&samples, &second))) << "已经在录时不能再开始";
  bench.advanceFrames(20000);
  static_cast<void>(bench.deck.level());  // 没有边沿监听时，磁带机在被读取时才处理到现在
  ASSERT_FALSE(samples.empty());
  EXPECT_EQ(samples.size() % 2, 0u) << "左右交错";
  EXPECT_NEAR(bench.deck.liveRecordedSeconds() * hw::TapeSource::SAMPLE_RATE, static_cast<double>(samples.size() / 2), 0.5) << "已录的时长与写出的帧数一致";
  EXPECT_FALSE(finished);
  bench.deck.setLiveInput({}, {});
  EXPECT_TRUE(finished) << "实时输入关闭时文件写完";
  EXPECT_FALSE(bench.deck.liveRecording());
}

TEST(TapeDeckLive, StoppingTheLiveRecordingFinishesTheFileButKeepsTheInputOpen) {
  struct Capture final : hw::TapeCaptureSink {
    explicit Capture(bool* done) : finished(done) {}
    void write(const std::int16_t*, std::size_t) override {}
    void finish() override { *finished = true; }
    bool* finished;
  };
  DeckBench bench;
  bool finished = false;
  bench.deck.setLiveInput([] { return liveSource(); }, "线路输入");
  ASSERT_TRUE(bench.deck.startLiveRecording(std::make_unique<Capture>(&finished)));
  bench.deck.stopLiveRecording();
  EXPECT_TRUE(finished);
  EXPECT_FALSE(bench.deck.liveRecording());
  EXPECT_TRUE(bench.deck.liveInputActive()) << "只结束录音，声音输入仍在监听";
  EXPECT_NO_THROW(bench.deck.stopLiveRecording()) << "没在录时没有效果";
}

TEST(TapeDeckLive, AnInputThatCannotBeOpenedLeavesTheLoadedTapeAlone) {
  DeckBench bench;
  bench.deck.load(std::make_unique<FakeSource>(squareWave({100}), false), "a.wav");
  bench.deck.setLiveInput([]() -> std::unique_ptr<hw::TapeSource> { return nullptr; }, "线路输入");
  EXPECT_TRUE(bench.deck.liveInputConfigured());
  EXPECT_FALSE(bench.deck.liveInputActive());
  EXPECT_EQ(bench.deck.name(), "a.wav");
  EXPECT_EQ(bench.deck.mode(), hw::TapeMode::Stopped);
}

TEST(TapeDeckLive, TheInputOpensWhenTheDeckIsBoundAndClosesWhenItIsUnbound) {
  TapeDeck deck;
  int opened = 0;
  deck.setLiveInput(
      [&opened] {
        ++opened;
        return liveSource();
      },
      "线路输入");
  EXPECT_EQ(opened, 0) << "没有接上主机时不打开设备";
  EXPECT_FALSE(deck.liveInputActive());
  MasterScheduler scheduler;
  deck.bind(scheduler, MASTER_HZ);
  EXPECT_EQ(opened, 1);
  EXPECT_TRUE(deck.liveInputActive());
  deck.unbind();
  EXPECT_FALSE(deck.liveInputActive());
  EXPECT_TRUE(deck.liveInputConfigured()) << "设置保留，下次通电再打开";
}

TEST(TapeDeckLive, LiveOutputSendsTheDataLineAsASquareWaveAndStaysSilentUntilTheLineIsRaised) {
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.setLiveOutput([&] { return std::make_unique<FakeSink>(&samples, &finished); });
  EXPECT_TRUE(bench.deck.liveOutputActive());
  bench.advanceFrames(960);
  std::vector<float> machineSound;
  bench.deck.mixAudio(machineSound);
  ASSERT_EQ(samples.size(), 320u);
  EXPECT_TRUE(std::all_of(samples.begin(), samples.end(), [](std::int16_t value) { return value == 0; })) << "数据线从没拉高过时输出静音";
  bench.deck.drive(true);
  bench.advanceFrames(960);
  bench.deck.mixAudio(machineSound);
  ASSERT_EQ(samples.size(), 640u);
  EXPECT_TRUE(std::all_of(samples.begin() + 320, samples.end(), [](std::int16_t value) { return value > 0; }));
  bench.deck.drive(false);
  bench.advanceFrames(960);
  bench.deck.mixAudio(machineSound);
  ASSERT_EQ(samples.size(), 960u);
  EXPECT_TRUE(std::all_of(samples.begin() + 640, samples.end(), [](std::int16_t value) { return value < 0; }));
  bench.deck.setLiveOutput({});
  EXPECT_TRUE(finished);
  EXPECT_FALSE(bench.deck.liveOutputActive());
}

TEST(TapeDeckLive, LiveOutputDoesNotMixTheMachineSound) {
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.setLiveOutput([&] { return std::make_unique<FakeSink>(&samples, &finished); });
  bench.advanceFrames(960);
  std::vector<float> machineSound(100, 0.5F);
  bench.deck.mixAudio(machineSound);
  ASSERT_EQ(samples.size(), 320u);
  EXPECT_TRUE(std::all_of(samples.begin(), samples.end(), [](std::int16_t value) { return value == 0; })) << "只送数据线，不送机器的声音";
}

TEST(TapeDeckLive, AnOutputThatCannotBeOpenedDiscardsTheSignalWithoutFailing) {
  DeckBench bench;
  bench.deck.setLiveOutput([]() -> std::unique_ptr<hw::TapeSink> { return nullptr; });
  EXPECT_TRUE(bench.deck.liveOutputConfigured());
  EXPECT_FALSE(bench.deck.liveOutputActive());
  bench.deck.drive(true);
  bench.advanceFrames(960);
  std::vector<float> machineSound;
  EXPECT_NO_THROW(bench.deck.mixAudio(machineSound));
}

TEST(TapeDeckLive, TheOutputClosesWhenTheDeckIsUnbound) {
  DeckBench bench;
  std::vector<std::int16_t> samples;
  bool finished = false;
  bench.deck.setLiveOutput([&] { return std::make_unique<FakeSink>(&samples, &finished); });
  bench.deck.unbind();
  EXPECT_TRUE(finished);
  EXPECT_FALSE(bench.deck.liveOutputActive());
  EXPECT_TRUE(bench.deck.liveOutputConfigured());
}


class SilentSource final : public hw::TapeSource {
 public:
  explicit SilentSource(std::size_t frames) : frames_(frames) {}
  std::size_t read(std::int16_t* interleaved, std::size_t frames) override {
    std::size_t count = 0;
    while (count < frames && cursor_ < frames_) {
      interleaved[count * 2] = 0;
      interleaved[count * 2 + 1] = 0;
      ++count;
      ++cursor_;
    }
    return count;
  }
  void rewind() override { cursor_ = 0; }
  void seek(std::uint64_t frame) override { cursor_ = frame; }
  [[nodiscard]] double durationSeconds() const override { return static_cast<double>(frames_) / SAMPLE_RATE; }
  [[nodiscard]] bool stereo() const override { return false; }

 private:
  std::size_t frames_;
  std::size_t cursor_{0};
};

/* 【Web 移植补丁】网页靠 positionSeconds/durationSeconds 画卷轴转角与两侧带卷大小，
   所以这两个值必须真的跟走带走；倒带后位置要回到 0，卷轴才会反向回卷。 */
TEST(TapeDeckWebReels, PositionTracksPlaybackAndRewindReturnsToZero) {
  DeckBench bench;
  constexpr std::size_t kFrames = 96'000;
  bench.deck.load(std::make_unique<SilentSource>(kFrames), "one-second.wav");

  EXPECT_NEAR(bench.deck.durationSeconds(), 1.0, 1e-9) << "时长必须等于源的长度";
  EXPECT_DOUBLE_EQ(bench.deck.positionSeconds(), 0.0);

  bench.deck.play();
  bench.advanceFrames(static_cast<std::int64_t>(kFrames / 2));
  EXPECT_NEAR(bench.deck.positionSeconds(), 0.5, 0.05) << "播放时位置应随时间推进";

  bench.advanceFrames(static_cast<std::int64_t>(kFrames / 2));
  EXPECT_NEAR(bench.deck.positionSeconds(), 1.0, 0.05) << "走满一秒应到带尾";

  bench.deck.seek(0.0);
  EXPECT_DOUBLE_EQ(bench.deck.positionSeconds(), 0.0) << "倒带后位置必须回到 0";
}

}  // namespace
