/*
 * ------------------------------------------------------------------------
 * 名称：platform-audio-device-catalog.hpp
 * 说明：系统声音设备目录的实现：用 miniaudio 列出声音输入与声音输出设备，按标识打开成磁带机的实时输入来源与实时输出去向。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：声音输入按 96 kHz 打开（TapeSource::SAMPLE_RATE），声音输出按 32 kHz 打开（TapeSink::SAMPLE_RATE），设备自己的采样率不同时由 miniaudio 转换；
 *       声音输出的音量固定满幅、不静音，磁带信号的幅度由数据线的电平决定，不受主机音量影响。
 * ------------------------------------------------------------------------
 */

#pragma once

#include "contracts/devices/audio-device-catalog.hpp"

namespace ember::infra::devices {

/** 系统声音设备目录。 */
class PlatformAudioDeviceCatalog final : public contracts::devices::AudioDeviceCatalog {
 public:
  [[nodiscard]] std::vector<contracts::devices::AudioEndpointInfo> inputs(std::string& failure) override;
  [[nodiscard]] std::vector<contracts::devices::AudioEndpointInfo> outputs(std::string& failure) override;
  [[nodiscard]] std::unique_ptr<contracts::hardware::TapeSource> openInput(const std::string& id, std::string& failure) override;
  [[nodiscard]] std::unique_ptr<contracts::hardware::TapeSink> openOutput(const std::string& id, std::string& failure) override;
};

}  // namespace ember::infra::devices
