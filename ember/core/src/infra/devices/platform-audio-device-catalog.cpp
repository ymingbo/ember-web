/*
 * ------------------------------------------------------------------------
 * 名称：platform-audio-device-catalog.cpp
 * 说明：系统声音设备目录的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "infra/devices/platform-audio-device-catalog.hpp"

#include <memory>
#include <utility>

#include "infra/devices/capture-tape-source.hpp"
#include "infra/devices/playback-tape-sink.hpp"
#include "platform/audio/audio-capture-open.hpp"
#include "platform/audio/audio-device-list.hpp"
#include "platform/audio/miniaudio-output.hpp"

namespace ember::infra::devices {

namespace {

namespace api = contracts::devices;
namespace hw = contracts::hardware;

std::vector<api::AudioEndpointInfo> listEndpoints(platform::AudioDeviceKind kind, std::string& failure) {
  std::vector<api::AudioEndpointInfo> result;
  for (auto& device : platform::listAudioDevices(kind, failure)) result.push_back(api::AudioEndpointInfo{std::move(device.id), std::move(device.name), device.isDefault, device.available, std::move(device.unavailableReason)});
  return result;
}

}  // namespace

std::vector<api::AudioEndpointInfo> PlatformAudioDeviceCatalog::inputs(std::string& failure) { return listEndpoints(platform::AudioDeviceKind::Capture, failure); }

std::vector<api::AudioEndpointInfo> PlatformAudioDeviceCatalog::outputs(std::string& failure) { return listEndpoints(platform::AudioDeviceKind::Playback, failure); }

std::unique_ptr<hw::TapeSource> PlatformAudioDeviceCatalog::openInput(const std::string& id, std::string& failure) {
  auto capture = platform::openAudioCapture(id, hw::TapeSource::SAMPLE_RATE, failure);
  if (capture == nullptr) return nullptr;
  return std::make_unique<CaptureTapeSource>(std::move(capture));
}

std::unique_ptr<hw::TapeSink> PlatformAudioDeviceCatalog::openOutput(const std::string& id, std::string& failure) {
  std::shared_ptr<platform::AudioOutput> output = platform::MiniaudioOutput::open(hw::TapeSink::SAMPLE_RATE, failure, id);
  if (output == nullptr) return nullptr;
  output->setVolume(100, false);
  output->setPlaying(true);
  return std::make_unique<PlaybackTapeSink>(std::move(output));
}

}  // namespace ember::infra::devices
