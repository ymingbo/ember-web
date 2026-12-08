/*
 * ------------------------------------------------------------------------
 * 名称：audio-capture.hpp
 * 说明：声音采集的抽象：系统的声音输入设备把采样送进缓冲，使用方在自己的线程里无阻塞地读走；有系统设备一种实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：采样固定是 32 位浮点、双声道、左右交错，范围 -1 到 1；设备只有一个声道时两个声道相同；
 *       设备回调在系统的实时线程，写进单生产者单消费者的无锁缓冲，使用方只在一个线程里读（磁带机在模拟线程上读）；
 *       缓冲写满时丢弃最新的采样并计数，使用方读到丢弃数变化就说明中间断过，可以放弃缓冲里过时的内容。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace ember::platform {

/** 声音采集。 */
class AudioCapture {
 public:
  /** 采集到的采样的声道数。 */
  static constexpr unsigned CHANNELS = 2;

  virtual ~AudioCapture() = default;

  /** 采样率（赫兹）。 */
  [[nodiscard]] virtual unsigned sampleRate() const = 0;

  /** 设备原来的声道数（1 或 2 等）：单声道设备采集到的两个声道相同。 */
  [[nodiscard]] virtual unsigned nativeChannels() const = 0;

  /** 缓冲里等待读走的帧数（某一时刻的近似值）。 */
  [[nodiscard]] virtual std::size_t availableFrames() const noexcept = 0;

  /**
   * 读出至多 out.size() / 2 帧，不阻塞。
   * @param out 输出缓冲，左右声道交错，大小必须是 2 的倍数。
   * @return 实际读出的帧数。
   */
  virtual std::size_t read(std::span<float> out) noexcept = 0;

  /** 丢弃缓冲里最旧的至多 frames 帧，返回实际丢弃的帧数。 */
  virtual std::size_t discard(std::size_t frames) noexcept = 0;

  /** 因缓冲写满而丢弃的帧数（累计）。 */
  [[nodiscard]] virtual std::uint64_t droppedFrames() const noexcept = 0;

  /** 设备是否已经停止（被拔掉或出错）。 */
  [[nodiscard]] virtual bool failed() const noexcept = 0;
};

}  // namespace ember::platform
