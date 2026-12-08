/*
 * ------------------------------------------------------------------------
 * 名称：playback-tape-sink.hpp
 * 说明：磁带机的实时输出去向：把磁带机补好的 32 kHz、单声道、16 位采样转成浮点，写进系统声音输出设备。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：声音输出设备按 TapeSink::SAMPLE_RATE 打开，设备自己的采样率不同时由 miniaudio 转换；
 *       写入不阻塞，设备来不及播放时丢弃多出来的采样；finish 让设备淡出，之后对象销毁时设备关闭。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "contracts/hardware/tape-deck.hpp"
#include "platform/audio/audio-output.hpp"

namespace ember::infra::devices {

/** 磁带机的实时输出去向。 */
class PlaybackTapeSink final : public contracts::hardware::TapeSink {
 public:
  /** @param output 已经打开的声音输出设备，采样率必须是 TapeSink::SAMPLE_RATE。 */
  explicit PlaybackTapeSink(std::shared_ptr<platform::AudioOutput> output);

  void write(const std::int16_t* samples, std::size_t count) override;
  void finish() override;

 private:
  std::shared_ptr<platform::AudioOutput> output_;
  std::vector<float> scratch_;
};

}  // namespace ember::infra::devices
