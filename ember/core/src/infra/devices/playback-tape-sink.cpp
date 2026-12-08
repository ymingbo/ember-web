/*
 * ------------------------------------------------------------------------
 * 名称：playback-tape-sink.cpp
 * 说明：磁带机实时输出去向的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "infra/devices/playback-tape-sink.hpp"

#include <span>
#include <utility>

namespace ember::infra::devices {

namespace {

/** 16 位采样换成浮点的比例。 */
constexpr float SAMPLE_SCALE = 1.0F / 32768.0F;

}  // namespace

PlaybackTapeSink::PlaybackTapeSink(std::shared_ptr<platform::AudioOutput> output) : output_(std::move(output)) {}

void PlaybackTapeSink::write(const std::int16_t* samples, std::size_t count) {
  scratch_.resize(count);
  for (std::size_t index = 0; index < count; ++index) scratch_[index] = static_cast<float>(samples[index]) * SAMPLE_SCALE;
  output_->write(std::span<const float>(scratch_.data(), count));
}

void PlaybackTapeSink::finish() { output_->setPlaying(false); }

}  // namespace ember::infra::devices
