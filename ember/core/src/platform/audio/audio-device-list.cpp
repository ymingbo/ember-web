/*
 * ------------------------------------------------------------------------
 * 名称：audio-device-list.cpp
 * 说明：系统声音设备列表的实现，以及设备标识的文字转换。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "platform/audio/audio-device-list.hpp"

#include "platform/audio/audio-capture-open.hpp"
#include "platform/audio/audio-endpoints.hpp"
#include "platform/audio/miniaudio-device-id.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::platform {

using ::ember::i18n::tr;

namespace audio_detail {

std::string deviceIdText(ma_backend backend, const ma_device_id& id) {
  std::string text = ma_get_backend_name(backend);
  text += ':';
#if defined(_WIN32)
  if (backend == ma_backend_wasapi) {
    std::string plain;
    bool ascii = true;
    for (const auto unit : id.wasapi) {
      if (unit == 0) break;
      if (unit > 0x7F) {
        ascii = false;
        break;
      }
      plain.push_back(static_cast<char>(unit));
    }
    if (ascii && !plain.empty()) return text + plain;
  }
#endif
  const auto* bytes = reinterpret_cast<const unsigned char*>(&id);
  std::size_t used = sizeof(id);
  while (used > 0 && bytes[used - 1] == 0) --used;
  constexpr const char* digits = "0123456789abcdef";
  text += 'x';
  for (std::size_t index = 0; index < used; ++index) {
    text += digits[bytes[index] >> 4];
    text += digits[bytes[index] & 0x0F];
  }
  return text;
}

bool findDeviceId(ma_context& context, ma_device_type type, const std::string& text, ma_device_id& found) {
  ma_device_info* playback = nullptr;
  ma_uint32 playbackCount = 0;
  ma_device_info* capture = nullptr;
  ma_uint32 captureCount = 0;
  if (ma_context_get_devices(&context, &playback, &playbackCount, &capture, &captureCount) != MA_SUCCESS) return false;
  const ma_device_info* infos = type == ma_device_type_capture ? capture : playback;
  const ma_uint32 count = type == ma_device_type_capture ? captureCount : playbackCount;
  for (ma_uint32 index = 0; index < count; ++index) {
    if (deviceIdText(context.backend, infos[index].id) == text) {
      found = infos[index].id;
      return true;
    }
  }
  return false;
}

}  // namespace audio_detail

std::vector<AudioDeviceInfo> listAudioDevices(AudioDeviceKind kind, std::string& failure) {
  ma_context context;
  const ma_result initialized = ma_context_init(nullptr, 0, nullptr, &context);
  if (initialized != MA_SUCCESS) {
    failure = ma_result_description(initialized);
    return {};
  }
  std::vector<AudioDeviceInfo> result;
  if (context.backend == ma_backend_null) {
    failure = tr("没有可用的系统声音设备");
    ma_context_uninit(&context);
    return result;
  }
  ma_device_info* playback = nullptr;
  ma_uint32 playbackCount = 0;
  ma_device_info* capture = nullptr;
  ma_uint32 captureCount = 0;
  const ma_result listed = ma_context_get_devices(&context, &playback, &playbackCount, &capture, &captureCount);
  if (listed != MA_SUCCESS) {
    failure = ma_result_description(listed);
    ma_context_uninit(&context);
    return result;
  }
  const ma_device_info* infos = kind == AudioDeviceKind::Capture ? capture : playback;
  const ma_uint32 count = kind == AudioDeviceKind::Capture ? captureCount : playbackCount;
  for (ma_uint32 index = 0; index < count; ++index) {
    AudioDeviceInfo info;
    info.id = audio_detail::deviceIdText(context.backend, infos[index].id);
    info.name = infos[index].name;
    info.isDefault = infos[index].isDefault != 0;
    result.push_back(std::move(info));
  }
  // Windows 的声音输入多一项“系统播放声音”：采集除本程序以外全部程序正在播放的声音；旧系统仍列出，标明用不了
  if (kind == AudioDeviceKind::Capture && context.backend == ma_backend_wasapi) {
    AudioDeviceInfo others;
    others.id = PROCESS_LOOPBACK_DEVICE_ID;
    others.name = tr("系统播放声音（不含 Ember 自己的声音）");
    if (!processLoopbackSupported()) {
      others.available = false;
      others.unavailableReason = tr("需要 Windows 11");
    }
    result.push_back(std::move(others));
  }
  const ma_backend backend = context.backend;
  ma_context_uninit(&context);
  // 已禁用或没有插入的端点跟在后面，让用户能预先选好
  if (backend == ma_backend_wasapi) {
    for (AudioDeviceInfo& inactive : listInactiveAudioEndpoints(kind)) {
      bool known = false;
      for (const AudioDeviceInfo& existing : result) known = known || existing.id == inactive.id;
      if (!known) result.push_back(std::move(inactive));
    }
  }
  return result;
}

}  // namespace ember::platform
