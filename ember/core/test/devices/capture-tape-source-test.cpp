/*
 * ------------------------------------------------------------------------
 * 名称：capture-tape-source-test.cpp
 * 说明：磁带机实时输入来源的测试：单声道设备的数据放在右声道、双声道设备两路保持原样、缓冲空时重复上一帧且永不返回 0、
 *       缓冲积得多时少取帧追上实时、积得太多时一次丢掉旧的、采集丢过采样后丢弃过时内容、没有总时长。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：用内存里的假采集设备，不打开真实的声音设备。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "infra/devices/capture-tape-source.hpp"

namespace {

namespace plat = ember::platform;
using ember::infra::devices::CaptureTapeSource;

/** 内存里的采集设备：测试往里放采样，来源按帧取走。 */
class FakeCapture final : public plat::AudioCapture {
 public:
  explicit FakeCapture(unsigned channels) : channels_(channels) {}

  /** 放进 count 帧，左右声道的值分别是 left 与 right。 */
  void push(std::size_t count, float left, float right) {
    for (std::size_t index = 0; index < count; ++index) {
      samples_.push_back(left);
      samples_.push_back(right);
    }
  }

  [[nodiscard]] unsigned sampleRate() const override { return 96000; }
  [[nodiscard]] unsigned nativeChannels() const override { return channels_; }
  [[nodiscard]] std::size_t availableFrames() const noexcept override { return samples_.size() / 2 - cursor_; }
  std::size_t read(std::span<float> out) noexcept override {
    const std::size_t frames = std::min(out.size() / 2, availableFrames());
    std::copy_n(samples_.begin() + static_cast<std::ptrdiff_t>(cursor_ * 2), frames * 2, out.begin());
    cursor_ += frames;
    return frames;
  }
  std::size_t discard(std::size_t frames) noexcept override {
    const std::size_t count = std::min(frames, availableFrames());
    cursor_ += count;
    return count;
  }
  [[nodiscard]] std::uint64_t droppedFrames() const noexcept override { return dropped; }
  [[nodiscard]] bool failed() const noexcept override { return false; }

  std::uint64_t dropped{0};

 private:
  unsigned channels_;
  std::vector<float> samples_;
  std::size_t cursor_{0};
};

/** 来源与它背后的假采集设备（来源持有设备，测试用裸指针往里放采样）。 */
struct Source {
  explicit Source(unsigned channels) {
    auto owned = std::make_unique<FakeCapture>(channels);
    capture = owned.get();
    source = std::make_unique<CaptureTapeSource>(std::move(owned));
  }
  FakeCapture* capture;
  std::unique_ptr<CaptureTapeSource> source;
};

TEST(CaptureTapeSource, AMonoDevicePutsTheDataOnTheRightChannelAndKeepsTheLeftSilent) {
  Source bench(1);
  EXPECT_FALSE(bench.source->stereo());
  bench.capture->push(10, 0.5F, 0.5F);
  std::vector<std::int16_t> out(200);
  ASSERT_EQ(bench.source->read(out.data(), 100), 10u);
  EXPECT_EQ(out[0], 0);
  EXPECT_EQ(out[1], 16384);
  EXPECT_EQ(out[18], 0);
  EXPECT_EQ(out[19], 16384);
}

TEST(CaptureTapeSource, AStereoDeviceKeepsBothChannels) {
  Source bench(2);
  EXPECT_TRUE(bench.source->stereo());
  bench.capture->push(4, -0.5F, 1.0F);
  std::vector<std::int16_t> out(200);
  ASSERT_EQ(bench.source->read(out.data(), 100), 4u);
  EXPECT_EQ(out[0], -16384);
  EXPECT_EQ(out[1], 32767);
}

TEST(CaptureTapeSource, AnEmptyBufferRepeatsTheLastFrameAndNeverReturnsZero) {
  Source bench(1);
  std::vector<std::int16_t> out(2 * CaptureTapeSource::HOLD_FRAMES * 2);
  EXPECT_EQ(bench.source->read(out.data(), 10), 10u) << "一开始没有数据，补静音";
  EXPECT_EQ(out[1], 0);
  bench.capture->push(3, 0.25F, 0.25F);
  ASSERT_EQ(bench.source->read(out.data(), 100), 3u);
  const std::size_t held = bench.source->read(out.data(), 1000);
  EXPECT_EQ(held, CaptureTapeSource::HOLD_FRAMES) << "一次最多补 HOLD_FRAMES 帧";
  EXPECT_EQ(out[1], 8192) << "重复上一帧，施密特比较器保持原状态";
  EXPECT_EQ(out[(held - 1) * 2 + 1], 8192);
}

TEST(CaptureTapeSource, ACatchUpDropsAFrameNowAndThenWhenTheBufferHoldsTooMuch) {
  Source bench(1);
  const std::size_t amount = CaptureTapeSource::CATCH_UP_FRAMES + 5000;
  bench.capture->push(amount, 0.1F, 0.1F);
  std::vector<std::int16_t> out(amount * 2);
  const std::size_t got = bench.source->read(out.data(), amount);
  EXPECT_LT(got, amount) << "积得多时少取几帧追上实时";
  EXPECT_GT(got, amount - amount / CaptureTapeSource::SKIP_INTERVAL - 2);
}

TEST(CaptureTapeSource, AHugeBacklogIsDroppedAtOnceAndOnlyTheLatestFramesRemain) {
  Source bench(1);
  const std::size_t amount = CaptureTapeSource::HARD_LIMIT_FRAMES + 6000;
  bench.capture->push(amount, 0.1F, 0.1F);
  std::vector<std::int16_t> out(amount * 2);
  EXPECT_EQ(bench.source->read(out.data(), amount), CaptureTapeSource::TARGET_FRAMES);
}

TEST(CaptureTapeSource, FramesDroppedByTheDeviceMakeTheBufferedContentStale) {
  Source bench(1);
  bench.capture->push(100, 0.5F, 0.5F);
  bench.capture->dropped = 7;
  std::vector<std::int16_t> out(2 * CaptureTapeSource::HOLD_FRAMES * 2);
  EXPECT_EQ(bench.source->read(out.data(), 1000), CaptureTapeSource::HOLD_FRAMES) << "过时的内容丢掉，改为补上一帧";
  EXPECT_EQ(out[1], 0) << "上一帧是静音，不是过时的 0.5";
}

TEST(CaptureTapeSource, ALiveSourceHasNoDurationAndIgnoresRewindAndSeek) {
  Source bench(1);
  EXPECT_EQ(bench.source->durationSeconds(), 0.0);
  bench.capture->push(5, 0.5F, 0.5F);
  bench.source->rewind();
  bench.source->seek(100);
  std::vector<std::int16_t> out(20);
  EXPECT_EQ(bench.source->read(out.data(), 10), 5u) << "倒带与定位没有效果";
  EXPECT_EQ(bench.source->read(out.data(), 0), 0u);
}

}  // namespace
