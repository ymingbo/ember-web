/*
 * ------------------------------------------------------------------------
 * 名称：audio-capture-open.cpp
 * 说明：按设备标识打开声音采集的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "platform/audio/audio-capture-open.hpp"

#include <utility>

#include "platform/audio/miniaudio-capture.hpp"
#include "platform/audio/process-loopback-capture.hpp"

namespace ember::platform {

std::unique_ptr<AudioCapture> openAudioCapture(const std::string& deviceId, unsigned sampleRate, std::string& failure) {
  if (deviceId == PROCESS_LOOPBACK_DEVICE_ID) return ProcessLoopbackCapture::open(sampleRate, failure);
  return MiniaudioCapture::open(deviceId, sampleRate, failure);
}

}  // namespace ember::platform
