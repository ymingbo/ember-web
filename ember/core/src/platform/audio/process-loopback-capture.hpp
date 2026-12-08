/*
 * ------------------------------------------------------------------------
 * 名称：process-loopback-capture.hpp
 * 说明：按进程回环采集：采集除本进程以外全部程序正在播放的声音（Windows 的进程回环接口），采样写进无锁环形缓冲。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：需要 Windows 10 build 20348 以上；miniaudio 的桌面版不能用这个接口（设备标识查不到虚拟设备），所以这里直接用 ActivateAudioInterfaceAsync；
 *       采集线程自己做 COM 初始化、激活与读取，打开时等它报告成功或失败；其他系统上 open 一律失败。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "platform/audio/audio-capture.hpp"

namespace ember::platform {

/** 采集除本进程以外全部声音的回环采集。 */
class ProcessLoopbackCapture final : public AudioCapture {
 public:
  /**
   * 开始采集（双声道、32 位浮点，采样率由系统转换）。
   * @param sampleRate 采样率（赫兹）。
   * @param failure 失败时写入原因。
   * @return 成功返回采集对象，失败返回空指针。
   */
  static std::unique_ptr<ProcessLoopbackCapture> open(unsigned sampleRate, std::string& failure);

  ~ProcessLoopbackCapture() override;

  ProcessLoopbackCapture(const ProcessLoopbackCapture&) = delete;
  ProcessLoopbackCapture& operator=(const ProcessLoopbackCapture&) = delete;

  [[nodiscard]] unsigned sampleRate() const override;
  [[nodiscard]] unsigned nativeChannels() const override { return CHANNELS; }
  [[nodiscard]] std::size_t availableFrames() const noexcept override;
  std::size_t read(std::span<float> out) noexcept override;
  std::size_t discard(std::size_t frames) noexcept override;
  [[nodiscard]] std::uint64_t droppedFrames() const noexcept override;
  [[nodiscard]] bool failed() const noexcept override;

 private:
  struct Impl;
  explicit ProcessLoopbackCapture(std::unique_ptr<Impl> impl);

  std::unique_ptr<Impl> impl_;
};

}  // namespace ember::platform
