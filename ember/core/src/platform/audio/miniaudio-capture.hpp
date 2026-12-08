/*
 * ------------------------------------------------------------------------
 * 名称：miniaudio-capture.hpp
 * 说明：系统声音采集：用 miniaudio 按设备标识打开一个声音输入设备，回调线程把采样写进无锁环形缓冲。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：设备初始化失败（设备不在、被独占、没有权限等）时 open 返回空指针并给出原因；
 *       设备回调只写缓冲，不加锁、不分配内存；设备被拔掉时 miniaudio 通知停止，failed 变为真；
 *       miniaudio 的头文件只在本目录的实现文件里包含，对外隐藏。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "platform/audio/audio-capture.hpp"

namespace ember::platform {

/** 经 miniaudio 采集系统声音输入设备。 */
class MiniaudioCapture final : public AudioCapture {
 public:
  /**
   * 打开声音输入设备并开始采集（双声道、32 位浮点，设备的格式与采样率不同时由 miniaudio 转换）。
   * @param deviceId 设备标识（见 audio-device-list.hpp）。
   * @param sampleRate 采样率（赫兹）。
   * @param failure 失败时写入原因。
   * @return 成功返回采集对象，失败返回空指针。
   */
  static std::unique_ptr<MiniaudioCapture> open(const std::string& deviceId, unsigned sampleRate, std::string& failure);

  ~MiniaudioCapture() override;

  MiniaudioCapture(const MiniaudioCapture&) = delete;
  MiniaudioCapture& operator=(const MiniaudioCapture&) = delete;

  [[nodiscard]] unsigned sampleRate() const override;
  [[nodiscard]] unsigned nativeChannels() const override;
  [[nodiscard]] std::size_t availableFrames() const noexcept override;
  std::size_t read(std::span<float> out) noexcept override;
  std::size_t discard(std::size_t frames) noexcept override;
  [[nodiscard]] std::uint64_t droppedFrames() const noexcept override;
  [[nodiscard]] bool failed() const noexcept override;

 private:
  struct Device;
  explicit MiniaudioCapture(std::unique_ptr<Device> device);

  std::unique_ptr<Device> device_;
};

}  // namespace ember::platform
