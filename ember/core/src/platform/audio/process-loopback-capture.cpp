/*
 * ------------------------------------------------------------------------
 * 名称：process-loopback-capture.cpp
 * 说明：按进程回环采集的实现：ActivateAudioInterfaceAsync 激活“排除本进程”的回环客户端，事件驱动读取，写进环形缓冲。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：环形缓冲 131072 个采样；采集线程是写入方，使用方的线程是读取方；设备没有声音可放时系统不送数据包，缓冲里没有新采样。
 * ------------------------------------------------------------------------
 */

#include "platform/audio/process-loopback-capture.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <functional>
#include <future>
#include <thread>
#include <utility>
#include <vector>

#include "platform/audio/audio-endpoints.hpp"
#include "platform/audio/sample-ring-buffer.hpp"
#include "shared/i18n/i18n.hpp"

#if defined(_WIN32)
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <wrl/client.h>
#endif

namespace ember::platform {

using ::ember::i18n::tr;

namespace {

/** 环形缓冲的容量（采样数，双声道交错）。 */
constexpr std::size_t RING_CAPACITY = 131072;
/** 丢弃缓冲里的旧采样时一次读掉的帧数。 */
constexpr std::size_t DISCARD_CHUNK_FRAMES = 2048;

/** 采集线程与使用方共享的状态。 */
struct LoopbackState {
  SampleRingBuffer ring{RING_CAPACITY};
  std::atomic<std::uint64_t> dropped{0};
  std::atomic<bool> stopped{false};
};

}  // namespace

#if defined(_WIN32)

namespace {

using Microsoft::WRL::ComPtr;

/** 客户端缓冲的时长（100 纳秒），即 200 毫秒。 */
constexpr REFERENCE_TIME BUFFER_DURATION = 2'000'000;
/** 没有数据事件时轮询缓冲的间隔与等待激活的上限（毫秒）。 */
constexpr DWORD POLL_MS = 20;
constexpr DWORD ACTIVATE_TIMEOUT_MS = 5000;

// 系统头文件在 Windows 7 目标下不提供这些定义，按 audioclientactivationparams.h 自己写；函数运行时从 mmdevapi.dll 取
constexpr int ACTIVATION_TYPE_PROCESS_LOOPBACK = 1;
constexpr int LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE = 1;
constexpr const wchar_t* VIRTUAL_DEVICE_PROCESS_LOOPBACK = L"VAD\\Process_Loopback";

struct ActivationParams {
  int activationType;
  DWORD targetProcessId;
  int loopbackMode;
};

using ActivateAudioInterfaceAsyncFn = HRESULT(WINAPI*)(LPCWSTR, REFIID, PROPVARIANT*, IActivateAudioInterfaceCompletionHandler*, IActivateAudioInterfaceAsyncOperation**);

std::string failureText(const char* step, HRESULT result) {
  char code[16];
  std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(result));
  return std::string(step) + "（HRESULT " + code + "）";
}

/** 激活完成的回调：只发信号，结果由调用方从异步操作里取。 */
class ActivationHandler final : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
 public:
  ActivationHandler() : done_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
  ActivationHandler(const ActivationHandler&) = delete;
  ActivationHandler& operator=(const ActivationHandler&) = delete;

  [[nodiscard]] HANDLE doneEvent() const { return done_; }

  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IActivateAudioInterfaceCompletionHandler)) {
      *object = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
    } else if (iid == __uuidof(IAgileObject)) {
      *object = static_cast<IAgileObject*>(this);
    } else {
      *object = nullptr;
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation* /*operation*/) override {
    SetEvent(done_);
    return S_OK;
  }

 private:
  ~ActivationHandler() {
    if (done_ != nullptr) CloseHandle(done_);
  }

  HANDLE done_;
  std::atomic<ULONG> references_{1};
};

/** 激活排除本进程的回环客户端并开始采集；成功返回空串，失败返回原因。 */
std::string startClient(unsigned sampleRate, HANDLE dataEvent, ComPtr<IAudioClient>& client, ComPtr<IAudioCaptureClient>& capture) {
  const HMODULE library = LoadLibraryW(L"mmdevapi.dll");
  const auto activate = library == nullptr ? nullptr : reinterpret_cast<ActivateAudioInterfaceAsyncFn>(reinterpret_cast<void*>(GetProcAddress(library, "ActivateAudioInterfaceAsync")));
  if (activate == nullptr) return tr("系统没有提供按进程采集的接口");

  ActivationParams params{ACTIVATION_TYPE_PROCESS_LOOPBACK, currentProcessId(), LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE};
  PROPVARIANT variant{};
  variant.vt = VT_BLOB;
  variant.blob.cbSize = sizeof(params);
  variant.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

  auto* handler = new ActivationHandler();
  ComPtr<IActivateAudioInterfaceCompletionHandler> handlerOwner;
  handlerOwner.Attach(handler);
  ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
  HRESULT result = activate(VIRTUAL_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &variant, handler, &operation);
  if (FAILED(result)) return failureText(tr("无法启动按进程采集，需要 Windows 10 build 20348 以上"), result);
  if (WaitForSingleObject(handler->doneEvent(), ACTIVATE_TIMEOUT_MS) != WAIT_OBJECT_0) return tr("按进程采集启动超时");

  HRESULT activated = E_FAIL;
  ComPtr<IUnknown> unknown;
  result = operation->GetActivateResult(&activated, &unknown);
  if (FAILED(result) || FAILED(activated)) return failureText(tr("按进程采集激活失败"), FAILED(result) ? result : activated);
  result = unknown.As(&client);
  if (FAILED(result)) return failureText(tr("取不到音频客户端"), result);

  WAVEFORMATEX format{};
  format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
  format.nChannels = AudioCapture::CHANNELS;
  format.nSamplesPerSec = sampleRate;
  format.wBitsPerSample = 32;
  format.nBlockAlign = static_cast<WORD>(format.nChannels * format.wBitsPerSample / 8);
  format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
  // 采样率与声道由系统转换成请求的格式
  result = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                              BUFFER_DURATION, 0, &format, nullptr);
  if (FAILED(result)) return failureText(tr("无法初始化按进程采集"), result);
  result = client->SetEventHandle(dataEvent);
  if (FAILED(result)) return failureText(tr("无法设置采集事件"), result);
  result = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(capture.GetAddressOf()));
  if (FAILED(result)) return failureText(tr("取不到采集服务"), result);
  result = client->Start();
  if (FAILED(result)) return failureText(tr("无法开始采集"), result);
  return {};
}

/** 读走系统已经送来的全部数据包，设备出错时返回 false。 */
bool drainPackets(IAudioCaptureClient& capture, LoopbackState& state, std::vector<float>& silence) {
  for (;;) {
    UINT32 frames = 0;
    if (FAILED(capture.GetNextPacketSize(&frames))) return false;
    if (frames == 0) return true;
    BYTE* data = nullptr;
    DWORD flags = 0;
    const HRESULT result = capture.GetBuffer(&data, &frames, &flags, nullptr, nullptr);
    if (FAILED(result)) return false;
    if (result == AUDCLNT_S_BUFFER_EMPTY) return true;
    const std::size_t wanted = static_cast<std::size_t>(frames) * AudioCapture::CHANNELS;
    if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr) {
      if (silence.size() < wanted) silence.assign(wanted, 0.0F);
      const std::size_t accepted = state.ring.write(std::span<const float>(silence.data(), wanted));
      if (accepted < wanted) state.dropped.fetch_add((wanted - accepted) / AudioCapture::CHANNELS, std::memory_order_relaxed);
    } else {
      const std::size_t accepted = state.ring.write(std::span<const float>(reinterpret_cast<const float*>(data), wanted));
      if (accepted < wanted) state.dropped.fetch_add((wanted - accepted) / AudioCapture::CHANNELS, std::memory_order_relaxed);
    }
    if (FAILED(capture.ReleaseBuffer(frames))) return false;
  }
}

/** 采集线程：初始化后通过 ready 报告结果，成功则一直读到收到停止信号。 */
void captureThread(LoopbackState& state, HANDLE stopEvent, unsigned sampleRate, std::promise<std::string> ready) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  HANDLE dataEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  ComPtr<IAudioClient> client;
  ComPtr<IAudioCaptureClient> capture;
  const std::string error = dataEvent == nullptr ? std::string(tr("无法创建采集事件")) : startClient(sampleRate, dataEvent, client, capture);
  ready.set_value(error);
  if (error.empty()) {
    const HANDLE waits[2] = {stopEvent, dataEvent};
    std::vector<float> silence;
    while (WaitForMultipleObjects(2, waits, FALSE, POLL_MS) != WAIT_OBJECT_0) {
      if (!drainPackets(*capture.Get(), state, silence)) {
        state.stopped.store(true, std::memory_order_relaxed);
        break;
      }
    }
    client->Stop();
  }
  capture.Reset();
  client.Reset();
  if (dataEvent != nullptr) CloseHandle(dataEvent);
  if (SUCCEEDED(com)) CoUninitialize();
}

}  // namespace

struct ProcessLoopbackCapture::Impl {
  explicit Impl(unsigned rate) : sampleRate(rate) {}

  ~Impl() {
    if (thread.joinable()) {
      SetEvent(stopEvent);
      thread.join();
    }
    if (stopEvent != nullptr) CloseHandle(stopEvent);
  }

  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  unsigned sampleRate;
  LoopbackState state;
  HANDLE stopEvent{nullptr};
  std::thread thread;
};

std::unique_ptr<ProcessLoopbackCapture> ProcessLoopbackCapture::open(unsigned sampleRate, std::string& failure) {
  if (!processLoopbackSupported()) {
    failure = tr("系统不支持按进程采集，需要 Windows 10 build 20348 以上");
    return nullptr;
  }
  auto impl = std::make_unique<Impl>(sampleRate);
  impl->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (impl->stopEvent == nullptr) {
    failure = tr("无法创建采集事件");
    return nullptr;
  }
  std::promise<std::string> ready;
  std::future<std::string> result = ready.get_future();
  impl->thread = std::thread(captureThread, std::ref(impl->state), impl->stopEvent, sampleRate, std::move(ready));
  const std::string error = result.get();
  if (!error.empty()) {
    failure = error;
    return nullptr;
  }
  return std::unique_ptr<ProcessLoopbackCapture>(new ProcessLoopbackCapture(std::move(impl)));
}

#else

struct ProcessLoopbackCapture::Impl {
  explicit Impl(unsigned rate) : sampleRate(rate) {}

  unsigned sampleRate;
  LoopbackState state;
};

std::unique_ptr<ProcessLoopbackCapture> ProcessLoopbackCapture::open(unsigned /*sampleRate*/, std::string& failure) {
  failure = tr("系统不支持按进程采集");
  return nullptr;
}

#endif

ProcessLoopbackCapture::ProcessLoopbackCapture(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

ProcessLoopbackCapture::~ProcessLoopbackCapture() = default;

unsigned ProcessLoopbackCapture::sampleRate() const { return impl_->sampleRate; }

std::size_t ProcessLoopbackCapture::availableFrames() const noexcept { return impl_->state.ring.size() / CHANNELS; }

std::size_t ProcessLoopbackCapture::read(std::span<float> out) noexcept {
  const std::size_t even = out.size() - out.size() % CHANNELS;
  return impl_->state.ring.read(out.first(even)) / CHANNELS;
}

std::size_t ProcessLoopbackCapture::discard(std::size_t frames) noexcept {
  std::vector<float> scratch;
  try {
    scratch.resize(DISCARD_CHUNK_FRAMES * CHANNELS);
  } catch (...) {
    return 0;
  }
  std::size_t done = 0;
  while (done < frames) {
    const std::size_t want = (std::min)(DISCARD_CHUNK_FRAMES, frames - done);
    const std::size_t got = impl_->state.ring.read(std::span<float>(scratch.data(), want * CHANNELS)) / CHANNELS;
    done += got;
    if (got < want) break;
  }
  return done;
}

std::uint64_t ProcessLoopbackCapture::droppedFrames() const noexcept { return impl_->state.dropped.load(std::memory_order_relaxed); }

bool ProcessLoopbackCapture::failed() const noexcept { return impl_->state.stopped.load(std::memory_order_relaxed); }

}  // namespace ember::platform
