/*
 * ------------------------------------------------------------------------
 * 名称：device-manager.cpp
 * 说明：设备接入服务的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/devices/device-manager.hpp"

#include <optional>
#include <utility>
#include <vector>

#include "contracts/devices/devices-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::logic::devices {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace {

namespace api = contracts::devices;
namespace hw = contracts::hardware;

constexpr const char* SOURCE_VIRTUAL = "virtual";
constexpr const char* SOURCE_PHYSICAL = "physical";
constexpr std::size_t MAX_ID_LENGTH = 512;
constexpr std::size_t MAX_NAME_LENGTH = 256;

bool sameEndpoint(const std::optional<api::AudioEndpoint>& left, const std::optional<api::AudioEndpoint>& right) {
  if (left.has_value() != right.has_value()) return false;
  return !left.has_value() || (left->id == right->id && left->name == right->name);
}

bool sameSetting(const api::TapeAttachmentSetting& left, const api::TapeAttachmentSetting& right) {
  return left.source == right.source && sameEndpoint(left.input, right.input) && sameEndpoint(left.output, right.output);
}

/** 检查一个声音设备：标识与名称都不能为空，也不能超过长度上限。 */
void validateEndpoint(const std::optional<api::AudioEndpoint>& endpoint, const char* label) {
  if (!endpoint.has_value()) return;
  if (endpoint->id.empty() || endpoint->id.size() > MAX_ID_LENGTH) throw shared::CoreError(api::ERROR_INVALID_ATTACHMENT, trf("{label}的设备标识不合格", {{"label", std::string(label)}}));
  if (endpoint->name.empty() || endpoint->name.size() > MAX_NAME_LENGTH) throw shared::CoreError(api::ERROR_INVALID_ATTACHMENT, trf("{label}的设备名称不合格", {{"label", std::string(label)}}));
}

void validate(const api::TapeAttachmentSetting& tape) {
  if (tape.source != SOURCE_VIRTUAL && tape.source != SOURCE_PHYSICAL) throw shared::CoreError(api::ERROR_INVALID_ATTACHMENT, tr("接入方式只能是虚拟设备或物理设备"));
  validateEndpoint(tape.input, tr("声音输入"));
  validateEndpoint(tape.output, tr("声音输出"));
}

api::TapeAttachmentSetting defaultSetting() {
  api::TapeAttachmentSetting setting;
  setting.source = SOURCE_VIRTUAL;
  return setting;
}

}  // namespace

DeviceManager::DeviceManager(std::shared_ptr<api::AttachmentStore> store, std::shared_ptr<api::AudioDeviceCatalog> audio, std::shared_ptr<hw::TapeLiveControl> deck,
                             std::shared_ptr<contracts::runtime::RuntimeService> runtime, std::shared_ptr<platform::EventSink> events, std::shared_ptr<platform::ErrorLog> errors, std::function<std::chrono::steady_clock::time_point()> now)
    : store_(std::move(store)), audio_(std::move(audio)), deck_(std::move(deck)), runtime_(std::move(runtime)), events_(std::move(events)), errors_(std::move(errors)), now_(std::move(now)), setting_(defaultSetting()) {
  if (!now_) now_ = [] { return std::chrono::steady_clock::now(); };
}

DeviceManager::~DeviceManager() = default;

void DeviceManager::start() {
  {
    const std::lock_guard lock(mutex_);
    setting_ = store_->load();
  }
  apply();
}

void DeviceManager::shutdown() {
  if (stopped_.exchange(true)) return;
  try {
    runtime_->runOnSimulation([this] {
      deck_->setLiveInput({}, {});
      deck_->setLiveOutput({});
    });
  } catch (const shared::CoreError&) {
    // 运行服务已经停止，磁带机上没有别的线程会再调用这些办法。
  }
}

void DeviceManager::logError(const std::string& code, const std::string& message, const std::string& reason, const std::string& device) const {
  if (errors_ == nullptr) return;
  errors_->write({"devices", code, message, {{"reason", reason}, {"device", device}}});
}

void DeviceManager::apply() {
  api::TapeAttachmentSetting setting;
  {
    const std::lock_guard lock(mutex_);
    setting = setting_;
  }
  const bool physical = setting.source == SOURCE_PHYSICAL;
  // 从虚拟切到物理时，虚拟磁带机先停止（即使没有选声音输入，数据线也不再跟着磁带走）
  const bool switchingToPhysical = physical && !appliedPhysical_.exchange(true);
  if (!physical) appliedPhysical_ = false;
  inputOpenFailed_ = false;
  outputOpenFailed_ = false;
  try {
    runtime_->runOnSimulation([&] {
      if (switchingToPhysical) deck_->stopVirtual();
      if (physical && setting.input) {
        const std::string id = setting.input->id;
        const std::string name = setting.input->name;
        deck_->setLiveInput(
            [this, id, name]() -> std::unique_ptr<hw::TapeSource> {
              std::string failure;
              auto source = audio_->openInput(id, failure);
              inputOpenFailed_ = source == nullptr;
              if (source == nullptr) logError("devices.inputOpenFailed", tr("无法打开声音输入设备，磁带机没有声音输入"), failure, name);
              return source;
            },
            name);
      } else {
        deck_->setLiveInput({}, {});
      }
      if (physical && setting.output) {
        const std::string id = setting.output->id;
        const std::string name = setting.output->name;
        deck_->setLiveOutput([this, id, name]() -> std::unique_ptr<hw::TapeSink> {
          std::string failure;
          auto sink = audio_->openOutput(id, failure);
          outputOpenFailed_ = sink == nullptr;
          if (sink == nullptr) logError("devices.outputOpenFailed", tr("无法打开声音输出设备，机器送出的磁带信号被丢弃"), failure, name);
          return sink;
        });
      } else {
        deck_->setLiveOutput({});
      }
    });
  } catch (const shared::CoreError& error) {
    if (error.code() != shared::ERROR_UNAVAILABLE) throw;
  }
}

void DeviceManager::refreshPresence() {
  Presence previous;
  {
    const std::lock_guard lock(mutex_);
    if (presence_.valid && now_() - presence_.at < PRESENCE_TTL) return;
    previous = presence_;
  }
  std::string inputFailure;
  std::string outputFailure;
  const auto inputs = audio_->inputs(inputFailure);
  const auto outputs = audio_->outputs(outputFailure);
  Presence fresh = previous;
  fresh.valid = true;
  fresh.at = now_();
  // 枚举失败时沿用上次的结果，免得设备状态来回跳
  if (!(inputs.empty() && !inputFailure.empty())) {
    fresh.inputs.clear();
    for (const auto& device : inputs) {
      if (device.available) fresh.inputs.insert(device.id);
    }
  }
  if (!(outputs.empty() && !outputFailure.empty())) {
    fresh.outputs.clear();
    for (const auto& device : outputs) {
      if (device.available) fresh.outputs.insert(device.id);
    }
  }
  bool reapply = false;
  {
    const std::lock_guard lock(mutex_);
    presence_ = fresh;
    if (previous.valid && setting_.source == SOURCE_PHYSICAL) {
      const bool inputAppeared = setting_.input && fresh.inputs.count(setting_.input->id) != 0 && previous.inputs.count(setting_.input->id) == 0;
      const bool outputAppeared = setting_.output && fresh.outputs.count(setting_.output->id) != 0 && previous.outputs.count(setting_.output->id) == 0;
      reapply = inputAppeared || outputAppeared;
    }
  }
  // 所选的设备重新出现：再打开一次
  if (reapply && !stopped_.load()) apply();
}

api::TapeAttachment DeviceManager::describe() const {
  api::TapeAttachment tape;
  tape.source = setting_.source;
  tape.input = setting_.input;
  tape.output = setting_.output;
  const bool physical = setting_.source == SOURCE_PHYSICAL;
  tape.inputConnected = setting_.input.has_value() && presence_.inputs.count(setting_.input->id) != 0 && !(physical && inputOpenFailed_.load());
  tape.outputConnected = setting_.output.has_value() && presence_.outputs.count(setting_.output->id) != 0 && !(physical && outputOpenFailed_.load());
  return tape;
}

void DeviceManager::announce(const api::TapeAttachment& tape) {
  if (events_ == nullptr) return;
  api::DevicesAttachmentsChangedData data;
  data.tape = tape;
  events_->publish(api::DEVICES_ATTACHMENTS_CHANGED_EVENT, nlohmann::json(data));
}

api::DevicesGetAttachmentsResult DeviceManager::getAttachments() {
  refreshPresence();
  const std::lock_guard lock(mutex_);
  api::DevicesGetAttachmentsResult result;
  result.tape = describe();
  return result;
}

api::DevicesSetAttachmentResult DeviceManager::setAttachment(const api::DevicesSetAttachmentParams& params) {
  validate(params.tape);
  bool changed = false;
  {
    const std::lock_guard lock(mutex_);
    if (!sameSetting(setting_, params.tape)) {
      setting_ = params.tape;
      changed = true;
    }
  }
  if (changed) {
    std::string failure;
    if (!store_->save(params.tape, failure)) logError("devices.saveFailed", tr("无法保存设备接入设置，设置只在本次运行里有效"), failure, std::string());
    apply();
  }
  refreshPresence();
  api::DevicesSetAttachmentResult result;
  {
    const std::lock_guard lock(mutex_);
    result.tape = describe();
  }
  if (changed) announce(result.tape);
  return result;
}

api::DevicesListResult DeviceManager::list(const api::DevicesListParams& params) {
  if (params.kind != "audioInput" && params.kind != "audioOutput") throw shared::CoreError(shared::ERROR_INVALID_PARAMS, tr("设备种类只能是声音输入或声音输出"));
  std::string failure;
  const auto devices = params.kind == "audioInput" ? audio_->inputs(failure) : audio_->outputs(failure);
  if (devices.empty() && !failure.empty()) throw shared::CoreError(api::ERROR_ENUMERATION_FAILED, trf("无法列出声音设备：{failure}", {{"failure", failure}}));
  api::DevicesListResult result;
  for (const auto& device : devices) {
    api::AudioDevice item{device.id, device.name, device.isDefault, device.available};
    if (!device.unavailableReason.empty()) item.unavailableReason = device.unavailableReason;
    result.devices.push_back(std::move(item));
  }
  return result;
}

bool DeviceManager::tapePhysical() {
  const std::lock_guard lock(mutex_);
  return setting_.source == SOURCE_PHYSICAL;
}

api::TapeCaptureState DeviceManager::tapeCapture() {
  api::TapeCaptureState state;
  try {
    runtime_->runOnSimulation([&] {
      state.inputOpen = deck_->liveInputActive();
      state.recording = deck_->liveRecording();
      state.seconds = deck_->liveRecordedSeconds();
    });
  } catch (const shared::CoreError& error) {
    if (error.code() != shared::ERROR_UNAVAILABLE) throw;
  }
  return state;
}

bool DeviceManager::startTapeCapture(std::unique_ptr<hw::TapeCaptureSink> sink) {
  bool started = false;
  try {
    runtime_->runOnSimulation([&] { started = deck_->startLiveRecording(std::move(sink)); });
  } catch (const shared::CoreError& error) {
    if (error.code() != shared::ERROR_UNAVAILABLE) throw;
  }
  return started;
}

void DeviceManager::stopTapeCapture() {
  try {
    runtime_->runOnSimulation([&] { deck_->stopLiveRecording(); });
  } catch (const shared::CoreError& error) {
    if (error.code() != shared::ERROR_UNAVAILABLE) throw;
  }
}

}  // namespace ember::logic::devices
