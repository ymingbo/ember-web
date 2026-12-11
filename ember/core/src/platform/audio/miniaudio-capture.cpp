/*
 * ------------------------------------------------------------------------
 * 名称：miniaudio-capture.cpp
 * 说明：系统声音采集的实现：miniaudio 的采集设备、数据回调与环形缓冲。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：环形缓冲 131072 个采样（双声道 65536 帧，96 kHz 时约 0.68 秒）；读取在使用方的线程，写入在设备回调线程，两边都不加锁。
 * ------------------------------------------------------------------------
 */

#include "platform/audio/miniaudio-capture.hpp"

#include <algorithm>
#include <atomic>
#include <vector>

#include "platform/audio/miniaudio-device-id.hpp"
#include "platform/audio/sample-ring-buffer.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::platform {

using ::ember::i18n::tr;

namespace {

/** 环形缓冲的容量（采样数，双声道交错）。 */
constexpr std::size_t RING_CAPACITY = 131072;
/** 设备的周期（毫秒）与周期数。 */
constexpr ma_uint32 PERIOD_MS = 10;
constexpr ma_uint32 PERIOD_COUNT = 3;
/** 丢弃缓冲里的旧采样时一次读掉的帧数。 */
constexpr std::size_t DISCARD_CHUNK_FRAMES = 2048;

/** 设备回调与使用方共享的状态。 */
struct CaptureState {
  SampleRingBuffer ring{RING_CAPACITY};
  std::atomic<std::uint64_t> dropped{0};
  std::atomic<bool> stopped{false};
};

/** 设备的数据回调：运行在系统的实时线程。 */
void dataCallback(ma_device* device, void* /*output*/, const void* input, ma_uint32 frames) {
  auto* state = static_cast<CaptureState*>(device->pUserData);
  if (input == nullptr) return;
  const std::size_t wanted = static_cast<std::size_t>(frames) * AudioCapture::CHANNELS;
  const std::size_t accepted = state->ring.write(std::span<const float>(static_cast<const float*>(input), wanted));
  if (accepted < wanted) state->dropped.fetch_add((wanted - accepted) / AudioCapture::CHANNELS, std::memory_order_relaxed);
}

/** 设备的通知回调：设备停止（被拔掉或出错）时记下。 */
void notificationCallback(const ma_device_notification* notification) {
  if (notification->type != ma_device_notification_type_stopped) return;
  auto* state = static_cast<CaptureState*>(notification->pDevice->pUserData);
  state->stopped.store(true, std::memory_order_relaxed);
}

/** miniaudio 的日志回调：只记下最近一条错误，打开失败时附在原因后面。 */
void errorLogCallback(void* userData, ma_uint32 level, const char* message) {
  if (level != MA_LOG_LEVEL_ERROR || message == nullptr) return;
  auto* lastError = static_cast<std::string*>(userData);
  *lastError = message;
  while (!lastError->empty() && (lastError->back() == '\n' || lastError->back() == '\r')) lastError->pop_back();
}

}  // namespace

struct MiniaudioCapture::Device {
  explicit Device(unsigned rate) : sampleRate(rate) {}

  ~Device() {
    if (initialized) ma_device_uninit(&device);
    if (contextInitialized) ma_context_uninit(&context);
    if (logInitialized) ma_log_uninit(&log);
  }

  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;

  unsigned sampleRate;
  unsigned channels{AudioCapture::CHANNELS};
  CaptureState state;
  // 上下文与设备一起释放（设备先于上下文），打开期间收集 miniaudio 的错误日志
  ma_log log{};
  bool logInitialized{false};
  std::string lastError;
  ma_context context{};
  bool contextInitialized{false};
  ma_device device{};
  bool initialized{false};
};

MiniaudioCapture::MiniaudioCapture(std::unique_ptr<Device> device) : device_(std::move(device)) {}

MiniaudioCapture::~MiniaudioCapture() = default;

std::unique_ptr<MiniaudioCapture> MiniaudioCapture::open(const std::string& deviceId, unsigned sampleRate, std::string& failure) {
  auto device = std::make_unique<Device>(sampleRate);
  // 自己持有上下文：设备初始化失败时不会悄悄换成别的后端，错误原因也留得住
  if (ma_log_init(nullptr, &device->log) == MA_SUCCESS) {
    device->logInitialized = true;
    ma_log_register_callback(&device->log, ma_log_callback_init(errorLogCallback, &device->lastError));
  }
  ma_context_config contextConfig = ma_context_config_init();
  if (device->logInitialized) contextConfig.pLog = &device->log;
  const ma_result contextResult = ma_context_init(nullptr, 0, &contextConfig, &device->context);
  if (contextResult != MA_SUCCESS) {
    failure = ma_result_description(contextResult);
    return nullptr;
  }
  device->contextInitialized = true;

  ma_device_id selected{};
  if (device->context.backend == ma_backend_null || !audio_detail::findDeviceId(device->context, ma_device_type_capture, deviceId, selected)) {
    failure = tr("找不到所选的声音输入设备");
    return nullptr;
  }

  ma_device_config config = ma_device_config_init(ma_device_type_capture);
  config.capture.pDeviceID = &selected;
  config.capture.format = ma_format_f32;
  config.capture.channels = AudioCapture::CHANNELS;
  config.sampleRate = sampleRate;
  config.periodSizeInMilliseconds = PERIOD_MS;
  config.periods = PERIOD_COUNT;
  config.dataCallback = dataCallback;
  config.notificationCallback = notificationCallback;
  config.pUserData = &device->state;

  ma_result result = ma_device_init(&device->context, &config, &device->device);
  if (result != MA_SUCCESS) {
    failure = ma_result_description(result);
    if (!device->lastError.empty()) failure += "：" + device->lastError;
    return nullptr;
  }
  device->initialized = true;
  device->channels = device->device.capture.internalChannels;
  result = ma_device_start(&device->device);
  if (result != MA_SUCCESS) {
    failure = ma_result_description(result);
    return nullptr;
  }
  return std::unique_ptr<MiniaudioCapture>(new MiniaudioCapture(std::move(device)));
}

unsigned MiniaudioCapture::sampleRate() const { return device_->sampleRate; }

unsigned MiniaudioCapture::nativeChannels() const { return device_->channels; }

std::size_t MiniaudioCapture::availableFrames() const noexcept { return device_->state.ring.size() / AudioCapture::CHANNELS; }

std::size_t MiniaudioCapture::read(std::span<float> out) noexcept {
  const std::size_t even = out.size() - out.size() % AudioCapture::CHANNELS;
  return device_->state.ring.read(out.first(even)) / AudioCapture::CHANNELS;
}

std::size_t MiniaudioCapture::discard(std::size_t frames) noexcept {
  std::vector<float> scratch;
  try {
    scratch.resize(DISCARD_CHUNK_FRAMES * AudioCapture::CHANNELS);
  } catch (...) {
    return 0;
  }
  std::size_t done = 0;
  while (done < frames) {
    const std::size_t want = std::min(DISCARD_CHUNK_FRAMES, frames - done);
    const std::size_t got = device_->state.ring.read(std::span<float>(scratch.data(), want * AudioCapture::CHANNELS)) / AudioCapture::CHANNELS;
    done += got;
    if (got < want) break;
  }
  return done;
}

std::uint64_t MiniaudioCapture::droppedFrames() const noexcept { return device_->state.dropped.load(std::memory_order_relaxed); }

bool MiniaudioCapture::failed() const noexcept { return device_->state.stopped.load(std::memory_order_relaxed); }

}  // namespace ember::platform
