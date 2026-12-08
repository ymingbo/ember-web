/*
 * ------------------------------------------------------------------------
 * 名称：capture-tape-source.cpp
 * 说明：磁带机实时输入来源的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "infra/devices/capture-tape-source.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ember::infra::devices {

namespace {

/** 浮点采样换成 16 位的比例。 */
constexpr float SAMPLE_SCALE = 32767.0F;

}  // namespace

CaptureTapeSource::CaptureTapeSource(std::unique_ptr<platform::AudioCapture> capture) : capture_(std::move(capture)), stereo_(capture_->nativeChannels() >= 2) { lastDropped_ = capture_->droppedFrames(); }

void CaptureTapeSource::convert(const float* frame, std::int16_t* out) const {
  const auto toSample = [](float value) { return static_cast<std::int16_t>(std::clamp(std::lround(value * SAMPLE_SCALE), -32768L, 32767L)); };
  if (stereo_) {
    out[0] = toSample(frame[0]);
    out[1] = toSample(frame[1]);
  } else {
    out[0] = 0;
    out[1] = toSample(frame[0]);
  }
}

std::size_t CaptureTapeSource::read(std::int16_t* interleaved, std::size_t frames) {
  if (frames == 0) return 0;
  // 采集中途丢过采样：缓冲里的内容已经过时
  const std::uint64_t dropped = capture_->droppedFrames();
  if (dropped != lastDropped_) {
    lastDropped_ = dropped;
    capture_->discard(capture_->availableFrames());
  }
  std::size_t available = capture_->availableFrames();
  if (available > HARD_LIMIT_FRAMES) {
    capture_->discard(available - TARGET_FRAMES);
    available = capture_->availableFrames();
  }
  if (available == 0) {
    const std::size_t count = std::min(frames, HOLD_FRAMES);
    for (std::size_t index = 0; index < count; ++index) {
      interleaved[index * 2] = last_[0];
      interleaved[index * 2 + 1] = last_[1];
    }
    return count;
  }
  const std::size_t want = std::min(frames, available);
  scratch_.resize(want * platform::AudioCapture::CHANNELS);
  const std::size_t got = capture_->read(scratch_);
  const bool catchingUp = available > CATCH_UP_FRAMES;
  std::size_t written = 0;
  for (std::size_t index = 0; index < got; ++index) {
    if (catchingUp && ++sinceSkip_ >= SKIP_INTERVAL) {
      sinceSkip_ = 0;
      // 一批里至少要留一帧，不然 read 会返回 0（磁带放完）
      if (index + 1 < got || written > 0) continue;
    }
    convert(&scratch_[index * platform::AudioCapture::CHANNELS], &last_[0]);
    interleaved[written * 2] = last_[0];
    interleaved[written * 2 + 1] = last_[1];
    ++written;
  }
  if (written == 0) {
    interleaved[0] = last_[0];
    interleaved[1] = last_[1];
    written = 1;
  }
  return written;
}

}  // namespace ember::infra::devices
