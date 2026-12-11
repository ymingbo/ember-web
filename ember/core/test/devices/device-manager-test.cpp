/*
 * ------------------------------------------------------------------------
 * 名称：device-manager-test.cpp
 * 说明：设备接入服务的测试：默认是虚拟设备、切到物理设备时保存并交给磁带机并发事件、内容没有变化时不再保存与发事件、
 *       所选设备不在时仍保持选中并显示未连接、设备重新出现后自动接上、打开设备失败的状态与日志、设置不合格时拒绝、
 *       列出全部声音设备、枚举失败的错误、切回虚拟设备后磁带机的实时接入被清除而选择保留、保存失败时设置照样生效、停止时清除。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：用真实的运行服务；接入设置的存取、声音设备目录与磁带机的实时接入接口都用内存里的替身。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../support/runtime-test-support.hpp"
#include "bootstrap/hardware/hardware-catalog.hpp"
#include "bootstrap/machines/machine-catalog.hpp"
#include "contracts/devices/devices-error.hpp"
#include "logic/devices/device-manager.hpp"
#include "logic/runtime/simulation-runtime.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace api = ember::contracts::devices;
namespace hw = ember::contracts::hardware;
using ember::logic::devices::DeviceManager;
using ember::test::SyncEventSink;

/** 一直返回数据的来源，只用来表示“设备打开了”。 */
class DummySource final : public hw::TapeSource {
 public:
  std::size_t read(std::int16_t* interleaved, std::size_t frames) override {
    std::fill(interleaved, interleaved + frames * 2, std::int16_t{0});
    return frames;
  }
  void rewind() override {}
  [[nodiscard]] double durationSeconds() const override { return 0.0; }
  [[nodiscard]] bool stereo() const override { return false; }
};

/** 什么也不做的去向。 */
class DummySink final : public hw::TapeSink {
 public:
  void write(const std::int16_t*, std::size_t) override {}
  void finish() override {}
};

/** 接入设置的存取替身：记录保存的内容，可以让保存失败。 */
class FakeStore final : public api::AttachmentStore {
 public:
  api::TapeAttachmentSetting load() override { return loaded; }
  bool save(const api::TapeAttachmentSetting& tape, std::string& failure) override {
    ++saves;
    if (failSave) {
      failure = "磁盘已满";
      return false;
    }
    saved = tape;
    return true;
  }
  api::TapeAttachmentSetting loaded{"virtual", std::nullopt, std::nullopt};
  std::optional<api::TapeAttachmentSetting> saved;
  int saves{0};
  bool failSave{false};
};

/** 声音设备目录替身：列表可以随时改，打开可以设为失败。 */
class FakeCatalog final : public api::AudioDeviceCatalog {
 public:
  std::vector<api::AudioEndpointInfo> inputs(std::string& failure) override {
    failure = inputFailure;
    return inputList;
  }
  std::vector<api::AudioEndpointInfo> outputs(std::string& failure) override {
    failure = outputFailure;
    return outputList;
  }
  std::unique_ptr<hw::TapeSource> openInput(const std::string&, std::string& failure) override {
    ++inputOpens;
    if (openInputFails) {
      failure = "设备被占用";
      return nullptr;
    }
    return std::make_unique<DummySource>();
  }
  std::unique_ptr<hw::TapeSink> openOutput(const std::string&, std::string& failure) override {
    ++outputOpens;
    if (openOutputFails) {
      failure = "设备被占用";
      return nullptr;
    }
    return std::make_unique<DummySink>();
  }
  std::vector<api::AudioEndpointInfo> inputList;
  std::vector<api::AudioEndpointInfo> outputList;
  std::string inputFailure;
  std::string outputFailure;
  bool openInputFails{false};
  bool openOutputFails{false};
  int inputOpens{0};
  int outputOpens{0};
};

/** 磁带机实时接入接口的替身：记下最近一次设置的打开办法。 */
class FakeLive final : public hw::TapeLiveControl {
 public:
  void setLiveInput(InputOpener opener, std::string name) override {
    input = std::move(opener);
    inputName = std::move(name);
    ++inputSets;
  }
  void setLiveOutput(OutputOpener opener) override {
    output = std::move(opener);
    ++outputSets;
  }
  [[nodiscard]] bool liveInputConfigured() const override { return static_cast<bool>(input); }
  [[nodiscard]] bool liveInputActive() const override { return inputActive; }
  [[nodiscard]] bool liveOutputConfigured() const override { return static_cast<bool>(output); }
  [[nodiscard]] bool liveOutputActive() const override { return false; }
  void stopVirtual() override { ++stops; }
  bool startLiveRecording(std::unique_ptr<hw::TapeCaptureSink> next) override {
    if (!inputActive || capture != nullptr) return false;
    capture = std::move(next);
    return true;
  }
  void stopLiveRecording() override {
    if (capture == nullptr) return;
    capture->finish();
    capture.reset();
  }
  [[nodiscard]] bool liveRecording() const override { return capture != nullptr; }
  [[nodiscard]] double liveRecordedSeconds() const override { return 2.5; }
  std::unique_ptr<hw::TapeCaptureSink> capture;
  /** 实时输入是否已经打开（测试决定）。 */
  bool inputActive{true};
  InputOpener input;
  OutputOpener output;
  std::string inputName;
  int inputSets{0};
  int outputSets{0};
  int stops{0};
};

api::AudioEndpoint endpoint(const std::string& id, const std::string& name) { return api::AudioEndpoint{id, name}; }

api::DevicesSetAttachmentParams physical(std::optional<api::AudioEndpoint> input, std::optional<api::AudioEndpoint> output) {
  api::DevicesSetAttachmentParams params;
  params.tape.source = "physical";
  params.tape.input = std::move(input);
  params.tape.output = std::move(output);
  return params;
}

api::DevicesSetAttachmentParams virtualParams() {
  api::DevicesSetAttachmentParams params;
  params.tape.source = "virtual";
  return params;
}

/** 管理器与它的替身、真实的运行服务。 */
struct Bench {
  Bench() {
    registry = std::make_shared<ember::infra::mappers::PluginRegistry>(ember::test::fcRegistryOptions());
    ember::logic::runtime::SimulationRuntimeOptions options;
    auto machines = std::make_shared<ember::bootstrap::MachineCatalog>(std::make_shared<ember::bootstrap::hardware::StandardHardwareCatalog>());
    options.machines = machines;
    options.mappers = registry;
    options.frames = frames;
    options.events = events;
    options.errors = errors;
    options.framesPerSecond = 0;
    runtime = std::make_shared<ember::logic::runtime::SimulationRuntime>(std::move(options));
    catalog->inputList = {{"in-1", "麦克风 (集成声卡)", true}, {"in-2", "线路输入 (USB 声卡)", false}};
    catalog->outputList = {{"out-1", "扬声器 (集成声卡)", true}, {"out-2", "耳机 (USB 声卡)", false}};
    manager = std::make_unique<DeviceManager>(store, catalog, live, runtime, events, errors, [this] { return clock; });
  }

  /** 设备列表缓存用的时钟，由测试推进。 */
  std::chrono::steady_clock::time_point clock{};
  std::shared_ptr<ember::infra::mappers::PluginRegistry> registry;
  std::shared_ptr<ember::test::FrameCapture> frames = std::make_shared<ember::test::FrameCapture>();
  std::shared_ptr<SyncEventSink> events = std::make_shared<SyncEventSink>();
  std::shared_ptr<ember::test::RecordingErrorLog> errors = std::make_shared<ember::test::RecordingErrorLog>();
  std::shared_ptr<FakeStore> store = std::make_shared<FakeStore>();
  std::shared_ptr<FakeCatalog> catalog = std::make_shared<FakeCatalog>();
  std::shared_ptr<FakeLive> live = std::make_shared<FakeLive>();
  std::shared_ptr<ember::logic::runtime::SimulationRuntime> runtime;
  std::unique_ptr<DeviceManager> manager;
};

/** 调用并取出错误码；没有抛出时返回空串。 */
template <typename Function>
std::string errorCodeOf(Function&& call) {
  try {
    call();
  } catch (const ember::shared::CoreError& error) {
    return std::string(error.code());
  }
  return {};
}

TEST(DeviceManager, DefaultsToVirtualAndConfiguresNothing) {
  Bench bench;
  bench.manager->start();
  const auto tape = bench.manager->getAttachments().tape;
  EXPECT_EQ(tape.source, "virtual");
  EXPECT_FALSE(tape.input.has_value());
  EXPECT_FALSE(tape.output.has_value());
  EXPECT_FALSE(bench.manager->tapePhysical());
  EXPECT_FALSE(bench.live->liveInputConfigured());
  EXPECT_FALSE(bench.live->liveOutputConfigured());
}

TEST(DeviceManager, StartHandsTheSavedSettingToTheDeck) {
  Bench bench;
  bench.store->loaded = physical(endpoint("in-1", "麦克风 (集成声卡)"), endpoint("out-1", "扬声器 (集成声卡)")).tape;
  bench.manager->start();
  EXPECT_TRUE(bench.manager->tapePhysical());
  EXPECT_TRUE(bench.live->liveInputConfigured());
  EXPECT_TRUE(bench.live->liveOutputConfigured());
  EXPECT_EQ(bench.live->inputName, "麦克风 (集成声卡)");
}

TEST(DeviceManager, TheSoundInputCanBeRecordedToAFileWhileItIsOpen) {
  struct Sink final : hw::TapeCaptureSink {
    explicit Sink(bool* done) : finished(done) {}
    void write(const std::int16_t*, std::size_t) override {}
    void finish() override { *finished = true; }
    bool* finished;
  };
  Bench bench;
  bench.manager->start();
  bool finished = false;
  auto state = bench.manager->tapeCapture();
  EXPECT_TRUE(state.inputOpen);
  EXPECT_FALSE(state.recording);
  EXPECT_TRUE(bench.manager->startTapeCapture(std::make_unique<Sink>(&finished)));
  state = bench.manager->tapeCapture();
  EXPECT_TRUE(state.recording);
  EXPECT_DOUBLE_EQ(state.seconds, 2.5);
  bool second = false;
  EXPECT_FALSE(bench.manager->startTapeCapture(std::make_unique<Sink>(&second))) << "已经在录时不能再开始";
  bench.manager->stopTapeCapture();
  EXPECT_TRUE(finished);
  EXPECT_FALSE(bench.manager->tapeCapture().recording);
  EXPECT_NO_THROW(bench.manager->stopTapeCapture()) << "没在录时停止没有效果";
  bench.live->inputActive = false;
  EXPECT_FALSE(bench.manager->tapeCapture().inputOpen);
  EXPECT_FALSE(bench.manager->startTapeCapture(std::make_unique<Sink>(&second))) << "声音输入没有打开时不能录";
}

TEST(DeviceManager, SettingPhysicalSavesConfiguresTheDeckAndPublishesOnce) {
  Bench bench;
  bench.manager->start();
  const auto result = bench.manager->setAttachment(physical(endpoint("in-2", "线路输入 (USB 声卡)"), endpoint("out-2", "耳机 (USB 声卡)")));
  EXPECT_EQ(result.tape.source, "physical");
  EXPECT_TRUE(result.tape.inputConnected);
  EXPECT_TRUE(result.tape.outputConnected);
  EXPECT_TRUE(bench.manager->tapePhysical());
  ASSERT_TRUE(bench.store->saved.has_value());
  EXPECT_EQ(bench.store->saved->source, "physical");
  EXPECT_EQ(bench.store->saved->input->id, "in-2");
  EXPECT_TRUE(bench.live->liveInputConfigured());
  EXPECT_TRUE(bench.live->liveOutputConfigured());
  EXPECT_EQ(bench.events->count("devices.attachmentsChanged"), 1);
  EXPECT_EQ(bench.events->last("devices.attachmentsChanged")["tape"]["source"], "physical");

  bench.manager->setAttachment(physical(endpoint("in-2", "线路输入 (USB 声卡)"), endpoint("out-2", "耳机 (USB 声卡)")));
  EXPECT_EQ(bench.store->saves, 1) << "内容没有变化时不再保存";
  EXPECT_EQ(bench.events->count("devices.attachmentsChanged"), 1) << "内容没有变化时不发事件";
}

TEST(DeviceManager, ASelectedDeviceThatIsMissingStaysSelectedAndShowsNotConnected) {
  Bench bench;
  bench.manager->start();
  const auto result = bench.manager->setAttachment(physical(endpoint("in-gone", "已拔掉的声卡"), std::nullopt));
  ASSERT_TRUE(result.tape.input.has_value());
  EXPECT_EQ(result.tape.input->name, "已拔掉的声卡");
  EXPECT_FALSE(result.tape.inputConnected);
  EXPECT_FALSE(result.tape.outputConnected);
  EXPECT_TRUE(bench.manager->tapePhysical()) << "设备不在也不退回虚拟";
  EXPECT_TRUE(bench.live->liveInputConfigured());
  EXPECT_FALSE(bench.live->liveOutputConfigured());
}

TEST(DeviceManager, ADeviceThatComesBackIsConnectedAgainAutomatically) {
  Bench bench;
  bench.manager->start();
  bench.manager->setAttachment(physical(endpoint("in-3", "后插上的声卡"), std::nullopt));
  EXPECT_FALSE(bench.manager->getAttachments().tape.inputConnected);
  const int setsBefore = bench.live->inputSets;
  bench.catalog->inputList.push_back({"in-3", "后插上的声卡", false});
  bench.clock += DeviceManager::PRESENCE_TTL + std::chrono::milliseconds(1);
  EXPECT_TRUE(bench.manager->getAttachments().tape.inputConnected);
  EXPECT_GT(bench.live->inputSets, setsBefore) << "设备重新出现后再交给磁带机打开一次";
}

TEST(DeviceManager, AFailedOpenIsReportedAndLogged) {
  Bench bench;
  bench.manager->start();
  bench.catalog->openInputFails = true;
  bench.catalog->openOutputFails = true;
  bench.manager->setAttachment(physical(endpoint("in-1", "麦克风 (集成声卡)"), endpoint("out-1", "扬声器 (集成声卡)")));
  ASSERT_TRUE(bench.live->liveInputConfigured());
  EXPECT_EQ(bench.live->input(), nullptr) << "打开失败返回空指针，磁带机保持原样";
  EXPECT_EQ(bench.live->output(), nullptr);
  const auto tape = bench.manager->getAttachments().tape;
  EXPECT_FALSE(tape.inputConnected);
  EXPECT_FALSE(tape.outputConnected);
  ASSERT_EQ(bench.errors->entries.size(), 2u);
  EXPECT_EQ(bench.errors->entries[0].code, "devices.inputOpenFailed");
  EXPECT_EQ(bench.errors->entries[1].code, "devices.outputOpenFailed");

  bench.catalog->openInputFails = false;
  EXPECT_NE(bench.live->input(), nullptr);
  EXPECT_TRUE(bench.manager->getAttachments().tape.inputConnected) << "再打开成功后恢复已连接";
}

TEST(DeviceManager, SwitchingFromVirtualToPhysicalStopsTheVirtualDeckOnceEvenWithoutAnInput) {
  Bench bench;
  bench.manager->start();
  EXPECT_EQ(bench.live->stops, 0);
  bench.manager->setAttachment(physical(std::nullopt, std::nullopt));
  EXPECT_EQ(bench.live->stops, 1) << "没有选声音输入时数据线也不再跟着虚拟磁带走";
  bench.manager->setAttachment(physical(endpoint("in-1", "麦克风 (集成声卡)"), std::nullopt));
  EXPECT_EQ(bench.live->stops, 1) << "物理设备之间换设备不再停止";
  bench.manager->setAttachment(virtualParams());
  EXPECT_EQ(bench.live->stops, 1);
  bench.manager->setAttachment(physical(std::nullopt, std::nullopt));
  EXPECT_EQ(bench.live->stops, 2) << "再次从虚拟切到物理时停止";
}

TEST(DeviceManager, ADisabledOrUnpluggedDeviceIsListedButNeverCountsAsConnected) {
  Bench bench;
  bench.manager->start();
  bench.catalog->inputList.push_back({"in-off", "立体声混音 (Realtek(R) Audio)", false, false});
  api::DevicesListParams params;
  params.kind = "audioInput";
  const auto inputs = bench.manager->list(params).devices;
  ASSERT_EQ(inputs.size(), 3u);
  EXPECT_TRUE(inputs[1].available);
  EXPECT_FALSE(inputs[2].available);
  EXPECT_EQ(inputs[2].name, "立体声混音 (Realtek(R) Audio)");
  const auto result = bench.manager->setAttachment(physical(endpoint("in-off", "立体声混音 (Realtek(R) Audio)"), std::nullopt));
  EXPECT_TRUE(result.tape.input.has_value()) << "可以先选中保存";
  EXPECT_FALSE(result.tape.inputConnected);
}

TEST(DeviceManager, ADeviceTheSystemCannotUseCarriesItsReasonInTheList) {
  Bench bench;
  bench.manager->start();
  bench.catalog->inputList.push_back({"loopback:other-processes", "系统播放声音（不含 Ember 自己的声音）", false, false, "需要 Windows 11"});
  api::DevicesListParams params;
  params.kind = "audioInput";
  const auto inputs = bench.manager->list(params).devices;
  ASSERT_EQ(inputs.size(), 3u);
  EXPECT_FALSE(inputs[1].unavailableReason.has_value()) << "普通设备没有原因";
  EXPECT_FALSE(inputs[2].available);
  EXPECT_EQ(inputs[2].unavailableReason, std::optional<std::string>("需要 Windows 11"));
  const auto result = bench.manager->setAttachment(physical(endpoint("loopback:other-processes", "系统播放声音（不含 Ember 自己的声音）"), std::nullopt));
  EXPECT_TRUE(result.tape.input.has_value()) << "可以选中保存";
  EXPECT_FALSE(result.tape.inputConnected) << "用不了的设备不算已连接";
}

TEST(DeviceManager, RejectsAnInvalidSetting) {
  Bench bench;
  bench.manager->start();
  EXPECT_EQ(errorCodeOf([&] { bench.manager->setAttachment(physical(endpoint("", "名称"), std::nullopt)); }), std::string(api::ERROR_INVALID_ATTACHMENT));
  EXPECT_EQ(errorCodeOf([&] { bench.manager->setAttachment(physical(endpoint("id", ""), std::nullopt)); }), std::string(api::ERROR_INVALID_ATTACHMENT));
  EXPECT_EQ(errorCodeOf([&] { bench.manager->setAttachment(physical(endpoint(std::string(513, 'x'), "名称"), std::nullopt)); }), std::string(api::ERROR_INVALID_ATTACHMENT));
  auto other = virtualParams();
  other.tape.source = "tape";
  EXPECT_EQ(errorCodeOf([&] { bench.manager->setAttachment(other); }), std::string(api::ERROR_INVALID_ATTACHMENT));
  EXPECT_FALSE(bench.manager->tapePhysical());
  EXPECT_EQ(bench.store->saves, 0) << "被拒绝的设置不保存";
}

TEST(DeviceManager, ListsEveryAvailableAudioDeviceOfTheRequestedKind) {
  Bench bench;
  bench.manager->start();
  api::DevicesListParams params;
  params.kind = "audioInput";
  const auto inputs = bench.manager->list(params).devices;
  ASSERT_EQ(inputs.size(), 2u);
  EXPECT_EQ(inputs[0].name, "麦克风 (集成声卡)");
  EXPECT_TRUE(inputs[0].isDefault);
  EXPECT_EQ(inputs[1].name, "线路输入 (USB 声卡)");
  EXPECT_FALSE(inputs[1].isDefault);
  params.kind = "audioOutput";
  const auto outputs = bench.manager->list(params).devices;
  ASSERT_EQ(outputs.size(), 2u);
  EXPECT_EQ(outputs[1].id, "out-2");
  params.kind = "floppy";
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(bench.manager->list(params)); }), std::string(ember::shared::ERROR_INVALID_PARAMS));
}

TEST(DeviceManager, AnEnumerationFailureIsReportedWhenNothingCouldBeListed) {
  Bench bench;
  bench.manager->start();
  bench.catalog->inputList.clear();
  bench.catalog->inputFailure = "系统的声音服务没有响应";
  api::DevicesListParams params;
  params.kind = "audioInput";
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(bench.manager->list(params)); }), std::string(api::ERROR_ENUMERATION_FAILED));
  bench.catalog->inputFailure.clear();
  EXPECT_TRUE(bench.manager->list(params).devices.empty()) << "没有设备但没有出错，列表为空";
}

TEST(DeviceManager, SwitchingBackToVirtualClearsTheDeckButKeepsTheChosenDevices) {
  Bench bench;
  bench.manager->start();
  bench.manager->setAttachment(physical(endpoint("in-1", "麦克风 (集成声卡)"), endpoint("out-1", "扬声器 (集成声卡)")));
  auto back = virtualParams();
  back.tape.input = endpoint("in-1", "麦克风 (集成声卡)");
  back.tape.output = endpoint("out-1", "扬声器 (集成声卡)");
  const auto result = bench.manager->setAttachment(back);
  EXPECT_EQ(result.tape.source, "virtual");
  EXPECT_FALSE(bench.manager->tapePhysical());
  EXPECT_FALSE(bench.live->liveInputConfigured());
  EXPECT_FALSE(bench.live->liveOutputConfigured());
  ASSERT_TRUE(result.tape.input.has_value()) << "虚拟时保留选择，切回物理时沿用";
  EXPECT_EQ(result.tape.input->id, "in-1");
  EXPECT_EQ(bench.events->count("devices.attachmentsChanged"), 2);
}

TEST(DeviceManager, ASaveFailureStillTakesEffectAndIsLogged) {
  Bench bench;
  bench.manager->start();
  bench.store->failSave = true;
  bench.manager->setAttachment(physical(endpoint("in-1", "麦克风 (集成声卡)"), std::nullopt));
  EXPECT_TRUE(bench.manager->tapePhysical());
  EXPECT_TRUE(bench.live->liveInputConfigured());
  ASSERT_EQ(bench.errors->entries.size(), 1u);
  EXPECT_EQ(bench.errors->entries[0].code, "devices.saveFailed");
}

TEST(DeviceManager, ShutdownClearsTheDeckAndCanBeCalledTwice) {
  Bench bench;
  bench.manager->start();
  bench.manager->setAttachment(physical(endpoint("in-1", "麦克风 (集成声卡)"), endpoint("out-1", "扬声器 (集成声卡)")));
  bench.manager->shutdown();
  EXPECT_FALSE(bench.live->liveInputConfigured());
  EXPECT_FALSE(bench.live->liveOutputConfigured());
  EXPECT_NO_THROW(bench.manager->shutdown());
}

}  // namespace
