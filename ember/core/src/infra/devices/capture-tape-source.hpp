/*
 * ------------------------------------------------------------------------
 * 名称：capture-tape-source.hpp
 * 说明：磁带机的实时输入来源：把系统声音输入设备的采集缓冲当作磁带的采样流，磁带机按模拟时间一批一批取走。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：采集在真实时间进行，磁带机按模拟时间取样，两边用缓冲衔接：
 *       缓冲里没有数据时重复上一帧（数据线的施密特比较器保持原来的状态），一次最多补 HOLD_FRAMES 帧，补多少帧缓冲里就晚多少；
 *       缓冲里积得比 CATCH_UP_FRAMES 多时（模拟比真实时间慢）每 SKIP_INTERVAL 帧少取一帧追上，一帧的差别对数据线没有影响；
 *       积得超过 HARD_LIMIT_FRAMES 时（模拟暂停了一阵）一次丢掉旧的，只留最近的 TARGET_FRAMES 帧；
 *       采集过程中缓冲写满而丢过采样时，缓冲里的内容已经过时，全部丢掉；
 *       单声道设备整路是数据线（右声道），左声道静音；双声道设备左声道是声音、右声道是数据（声像磁带）；
 *       没有总时长，不会放完，倒带与定位没有效果；read 永远不阻塞、不返回 0。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "contracts/hardware/tape-deck.hpp"
#include "platform/audio/audio-capture.hpp"

namespace ember::infra::devices {

/** 磁带机的实时输入来源。 */
class CaptureTapeSource final : public contracts::hardware::TapeSource {
 public:
  /** 缓冲里没有数据时一次最多补的帧数。 */
  static constexpr std::size_t HOLD_FRAMES = 256;
  /** 缓冲追上实时后保留的帧数（50 毫秒）。 */
  static constexpr std::size_t TARGET_FRAMES = 4800;
  /** 缓冲积得比这个多就开始每 SKIP_INTERVAL 帧少取一帧（100 毫秒）。 */
  static constexpr std::size_t CATCH_UP_FRAMES = 9600;
  /** 缓冲积得比这个多就一次丢掉旧的（250 毫秒）。 */
  static constexpr std::size_t HARD_LIMIT_FRAMES = 24000;
  /** 追赶时每隔多少帧少取一帧。 */
  static constexpr std::size_t SKIP_INTERVAL = 128;

  /** @param capture 已经打开的采集设备，采样率必须是 TapeSource::SAMPLE_RATE。 */
  explicit CaptureTapeSource(std::unique_ptr<platform::AudioCapture> capture);

  std::size_t read(std::int16_t* interleaved, std::size_t frames) override;
  void rewind() override {}
  void seek(std::uint64_t /*frame*/) override {}
  [[nodiscard]] double durationSeconds() const override { return 0.0; }
  [[nodiscard]] bool stereo() const override { return stereo_; }

  /** 采集设备是否已经停止（被拔掉或出错）。 */
  [[nodiscard]] bool deviceFailed() const { return capture_->failed(); }

 private:
  /** 把采集到的一帧（浮点）换成 16 位，写进 out。 */
  void convert(const float* frame, std::int16_t* out) const;

  std::unique_ptr<platform::AudioCapture> capture_;
  bool stereo_;
  std::uint64_t lastDropped_{0};
  /** 距上一次少取一帧过了多少帧。 */
  std::size_t sinceSkip_{0};
  /** 上一帧（左右声道），没有数据时重复它。 */
  std::array<std::int16_t, 2> last_{0, 0};
  std::vector<float> scratch_;
};

}  // namespace ember::infra::devices
