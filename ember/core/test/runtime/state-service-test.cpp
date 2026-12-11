/*
 * ------------------------------------------------------------------------
 * 名称：state-service-test.cpp
 * 说明：即时存档的测试：存档文件的编码与解码，存档槽（存档、
 *       读档、列表），用户选定的文件，调试输出目录里的文件，
 *       机型与卡带对不上、槽是空的、文件损坏等错误。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：用真实的运行服务与经典 FC；存档文件与调试输出目录用内存里的假实现。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../support/runtime-test-support.hpp"
#include "bootstrap/hardware/hardware-catalog.hpp"
#include "bootstrap/machines/machine-catalog.hpp"
#include "contracts/output/debug-file-writer.hpp"
#include "contracts/output/screenshot-service.hpp"
#include "contracts/states/state-error.hpp"
#include "contracts/states/state-files.hpp"
#include "logic/runtime/simulation-runtime.hpp"
#include "logic/states/local-state-service.hpp"
#include "logic/states/state-file-format.hpp"
#include "platform/audio/null-audio-output.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace rt = ember::contracts::runtime;
namespace api = ember::contracts::states;
using ember::bootstrap::MachineCatalog;
using ember::logic::runtime::SimulationRuntime;
using ember::logic::runtime::SimulationRuntimeOptions;
using ember::logic::states::LocalStateService;
using ember::logic::states::StateFileContent;
using ember::shared::CoreError;
using ember::test::SyncEventSink;

/** 存档文件放在内存里的假实现。 */
class MemoryStateFiles final : public api::StateFiles {
 public:
  [[nodiscard]] std::string slotPath(const std::string& identity, int slot) const override { return "slots/" + identity + "/slot-" + std::to_string(slot) + ".es"; }
  void write(const std::string& path, std::span<const std::uint8_t> bytes) override { files[path] = std::vector<std::uint8_t>(bytes.begin(), bytes.end()); }
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> read(const std::string& path, std::size_t) override {
    const auto found = files.find(path);
    if (found == files.end()) return std::nullopt;
    return found->second;
  }

  std::map<std::string, std::vector<std::uint8_t>> files;
};

/** 调试输出目录放在内存里的假实现。 */
class MemoryDebugFiles final : public ember::contracts::output::DebugFileWriter {
 public:
  void validateName(const std::string& name) const override {
    if (name.empty() || name.find('/') != std::string::npos) throw CoreError(ember::contracts::output::ERROR_INVALID_FILE_NAME, "文件名不合格");
  }
  std::string writeLines(const std::string&, const std::vector<std::string>&) override { return {}; }
  std::string writeBytes(const std::string& fileName, std::span<const std::uint8_t> bytes) override {
    validateName(fileName);
    files[fileName] = std::vector<std::uint8_t>(bytes.begin(), bytes.end());
    return "out/" + fileName;
  }
  std::vector<std::uint8_t> readBytes(const std::string& fileName, std::size_t) override {
    validateName(fileName);
    const auto found = files.find(fileName);
    if (found == files.end()) throw CoreError(ember::contracts::output::ERROR_FILE_NOT_FOUND, "没有这个文件");
    return found->second;
  }
  std::vector<std::uint8_t> encodePng(std::uint32_t, std::uint32_t, const std::vector<std::uint8_t>&) override { return {}; }
  ember::contracts::output::DecodedImage decodePng(std::span<const std::uint8_t>) override { return {}; }

  std::map<std::string, std::vector<std::uint8_t>> files;
};

/** 运行服务、存档服务与它们用到的一切。 */
struct Rig {
  Rig() {
    registry = std::make_shared<ember::infra::mappers::PluginRegistry>(ember::test::fcRegistryOptions());
    registry->installPackage(ember::test::officialPluginPackage("nrom"));
    SimulationRuntimeOptions options;
    options.machines = std::make_shared<MachineCatalog>(std::make_shared<ember::bootstrap::hardware::StandardHardwareCatalog>());
    options.mappers = registry;
    options.frames = std::make_shared<ember::test::FrameCapture>();
    options.audio = std::make_shared<ember::platform::NullAudioOutput>();
    options.events = events;
    options.errors = std::make_shared<ember::test::RecordingErrorLog>();
    options.framesPerSecond = 0;
    runtime = std::make_shared<SimulationRuntime>(std::move(options));
    service = std::make_unique<LocalStateService>(runtime, files, debugFiles, events);
  }

  rt::CartridgeInsertion insertion(const std::vector<std::uint8_t>& file, bool powerOn = true) const {
    const ember::logic::cartridges::InesCartridgeLoader loader(registry);
    auto plan = loader.plan(file);
    rt::CartridgeInsertion result;
    result.image = std::move(plan.image);
    result.match = std::move(plan.match);
    result.source = "test.nes";
    result.powerOn = powerOn;
    result.resume = false;
    return result;
  }

  /** 授权运行指定的帧数，等它跑完。 */
  void runFrames(std::int64_t frames) const { runtime->startRun(rt::RunQuota{rt::RunUnit::Frames, frames}).get(); }

  /** 读出计数程序的 16 位计数。 */
  [[nodiscard]] unsigned counter() const {
    std::uint8_t bytes[2] = {0, 0};
    runtime->useMachine([&](ember::contracts::hardware::Machine& machine) { machine.debugger()->readMemory("cpu", 0x10, bytes); });
    return static_cast<unsigned>(bytes[0]) | (static_cast<unsigned>(bytes[1]) << 8U);
  }

  std::shared_ptr<ember::infra::mappers::PluginRegistry> registry;
  std::shared_ptr<SyncEventSink> events = std::make_shared<SyncEventSink>();
  std::shared_ptr<MemoryStateFiles> files = std::make_shared<MemoryStateFiles>();
  std::shared_ptr<MemoryDebugFiles> debugFiles = std::make_shared<MemoryDebugFiles>();
  std::shared_ptr<SimulationRuntime> runtime;
  std::unique_ptr<LocalStateService> service;
};

/** 一直把 $10、$11 组成的 16 位计数加一的卡带。 */
std::vector<std::uint8_t> counterRom() {
  ember::test::Assembler main(0x8000);
  main.incAbs(0x10).bne(0x8000).incAbs(0x11).jmp(0x8000);
  return ember::test::makeInesFile(main.bytes());
}

/** 空转的卡带（与计数卡带的校验和不同）。 */
std::vector<std::uint8_t> idleRom() {
  ember::test::Assembler main(0x8000);
  main.jmpSelf();
  return ember::test::makeInesFile(main.bytes());
}

/** 调用并取出错误码；没有抛出时返回空串。 */
template <typename Function>
std::string errorCodeOf(Function&& call) {
  try {
    call();
  } catch (const CoreError& error) {
    return std::string(error.code());
  }
  return {};
}

TEST(StateFileFormat, ContentSurvivesEncodingAndDecoding) {
  StateFileContent content;
  content.identity = "fc:ABCD1234";
  content.savedAt = 1'700'000'000;
  content.frame = 321;
  content.machine = {1, 2, 3, 4, 5};
  content.region = "pal";
  const auto decoded = ember::logic::states::decodeStateFile(ember::logic::states::encodeStateFile(content));
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->identity, "fc:ABCD1234");
  EXPECT_EQ(decoded->region, "pal");
  EXPECT_EQ(decoded->savedAt, 1'700'000'000u);
  EXPECT_EQ(decoded->frame, 321u);
  EXPECT_EQ(decoded->machine, (std::vector<std::uint8_t>{1, 2, 3, 4, 5}));
}

TEST(StateFileFormat, AWrongMagicVersionOrLengthIsRejected) {
  StateFileContent content;
  content.identity = "fc:1";
  content.machine = {9, 9, 9};
  const auto good = ember::logic::states::encodeStateFile(content);
  EXPECT_FALSE(ember::logic::states::decodeStateFile({}).has_value());

  auto badMagic = good;
  badMagic[0] ^= 0xFF;
  EXPECT_FALSE(ember::logic::states::decodeStateFile(badMagic).has_value());

  auto badVersion = good;
  badVersion[4] = 99;
  EXPECT_FALSE(ember::logic::states::decodeStateFile(badVersion).has_value());

  const std::vector<std::uint8_t> truncated(good.begin(), good.end() - 1);
  EXPECT_FALSE(ember::logic::states::decodeStateFile(truncated).has_value());

  auto trailing = good;
  trailing.push_back(0);
  EXPECT_FALSE(ember::logic::states::decodeStateFile(trailing).has_value());
}

TEST(StateFileFormat, OnlyTheKnownRegionsAreAccepted) {
  StateFileContent content;
  content.identity = "fc:1";
  content.machine = {1};
  for (const char* region : {"", "auto", "ntsc", "pal", "dendy"}) {
    content.region = region;
    EXPECT_TRUE(ember::logic::states::decodeStateFile(ember::logic::states::encodeStateFile(content)).has_value()) << region;
  }
  for (const char* region : {"secam", "PAL"}) {
    content.region = region;
    EXPECT_FALSE(ember::logic::states::decodeStateFile(ember::logic::states::encodeStateFile(content)).has_value()) << region;
  }
}

TEST(StateService, ASlotKeepsTheStateAndLoadingItBringsTheMachineBack) {
  Rig rig;
  rig.runtime->insertCartridge(rig.insertion(counterRom()));
  rig.runFrames(3);
  const auto savedCounter = rig.counter();

  const auto record = rig.service->saveSlot(2);
  EXPECT_EQ(record.slot, 2);
  EXPECT_TRUE(record.used);
  EXPECT_GT(record.savedAt, 0u);
  EXPECT_EQ(record.frame, 3u);
  EXPECT_EQ(rig.events->count("states.slotsChanged"), 1);

  rig.runFrames(4);
  ASSERT_NE(rig.counter(), savedCounter);
  rig.service->loadSlot(2);
  EXPECT_EQ(rig.counter(), savedCounter);
  EXPECT_EQ(rig.runtime->status().frame, 3);
}

TEST(StateService, ASlotKeepsTheManualRegionAndLoadingItBringsTheRegionBack) {
  Rig rig;
  rig.runtime->setRegionOverride(ember::contracts::hardware::Region::Pal);
  rig.runtime->insertCartridge(rig.insertion(counterRom()));
  rig.runFrames(3);
  const auto savedCounter = rig.counter();
  rig.service->saveSlot(1);

  rig.runtime->setRegionOverride(ember::contracts::hardware::Region::Ntsc);
  EXPECT_EQ(rig.runtime->status().region.value_or(""), "ntsc");
  rig.service->loadSlot(1);
  const auto status = rig.runtime->status();
  EXPECT_EQ(status.regionSetting, "pal");
  EXPECT_EQ(status.region.value_or(""), "pal");
  EXPECT_EQ(rig.counter(), savedCounter);
  EXPECT_EQ(status.frame, 3);
}

TEST(StateService, TheListShowsWhichSlotsAreUsedForThisMachineAndCartridgeOnly) {
  Rig rig;
  rig.runtime->insertCartridge(rig.insertion(counterRom()));
  auto listing = rig.service->slots();
  EXPECT_TRUE(listing.supported);
  ASSERT_EQ(listing.slots.size(), 10u);
  for (const auto& slot : listing.slots) EXPECT_FALSE(slot.used);

  rig.service->saveSlot(1);
  rig.service->saveSlot(10);
  listing = rig.service->slots();
  EXPECT_TRUE(listing.slots[0].used);
  EXPECT_FALSE(listing.slots[1].used);
  EXPECT_TRUE(listing.slots[9].used);

  /* 换一张卡带，槽按卡带分开，所以又是空的。 */
  rig.runtime->insertCartridge(rig.insertion(idleRom()));
  listing = rig.service->slots();
  EXPECT_TRUE(listing.supported);
  for (const auto& slot : listing.slots) EXPECT_FALSE(slot.used);
}

TEST(StateService, TheListIsEmptyAndUnsupportedWithoutAPoweredMachine) {
  Rig rig;
  auto listing = rig.service->slots();
  EXPECT_FALSE(listing.supported);
  EXPECT_EQ(listing.slots.size(), 10u);

  rig.runtime->insertCartridge(rig.insertion(counterRom(), false));
  listing = rig.service->slots();
  EXPECT_FALSE(listing.supported) << "没有通电时不能存档";
}

TEST(StateService, ErrorsCarryTheStatesCodes) {
  Rig rig;
  EXPECT_EQ(errorCodeOf([&] { rig.service->saveSlot(1); }), api::ERROR_NO_MACHINE);
  EXPECT_EQ(errorCodeOf([&] { rig.service->loadSlot(1); }), api::ERROR_NO_MACHINE);

  rig.runtime->insertCartridge(rig.insertion(counterRom(), false));
  EXPECT_EQ(errorCodeOf([&] { rig.service->saveSlot(1); }), api::ERROR_NOT_POWERED);

  rig.runtime->powerOn(false);
  EXPECT_EQ(errorCodeOf([&] { rig.service->loadSlot(3); }), api::ERROR_SLOT_EMPTY);
  EXPECT_THROW(rig.service->saveSlot(0), ember::shared::SchemaError);
  EXPECT_THROW(rig.service->saveSlot(11), ember::shared::SchemaError);
}

TEST(StateService, AFileFromAnotherCartridgeOrABrokenFileIsRejectedBeforeTouchingTheMachine) {
  Rig rig;
  rig.runtime->insertCartridge(rig.insertion(counterRom()));
  rig.runFrames(2);
  rig.service->saveFile("saved.es");
  ASSERT_EQ(rig.files->files.count("saved.es"), 1u);

  rig.runtime->insertCartridge(rig.insertion(idleRom()));
  rig.runFrames(1);
  EXPECT_EQ(errorCodeOf([&] { rig.service->loadFile("saved.es"); }), api::ERROR_MISMATCH);
  EXPECT_EQ(rig.runtime->status().frame, 1) << "对不上的存档不能改动机器";

  rig.files->files["broken.es"] = {1, 2, 3};
  EXPECT_EQ(errorCodeOf([&] { rig.service->loadFile("broken.es"); }), api::ERROR_INVALID_FILE);
  EXPECT_EQ(errorCodeOf([&] { rig.service->loadFile("missing.es"); }), api::ERROR_FILE_FAILED);
}

TEST(StateService, AFileSavedFromTheSameCartridgeLoadsBack) {
  Rig rig;
  rig.runtime->insertCartridge(rig.insertion(counterRom()));
  rig.runFrames(3);
  const auto savedCounter = rig.counter();
  rig.service->saveFile("saved.es");
  rig.runFrames(5);
  ASSERT_NE(rig.counter(), savedCounter);
  rig.service->loadFile("saved.es");
  EXPECT_EQ(rig.counter(), savedCounter);
}

TEST(StateService, ExportAndImportUseTheDebugOutputDirectoryAndItsFileNameRules) {
  Rig rig;
  rig.runtime->insertCartridge(rig.insertion(counterRom()));
  rig.runFrames(3);
  const auto savedCounter = rig.counter();
  const auto report = rig.service->exportToOutput("run.es");
  EXPECT_EQ(report.file, "out/run.es");
  EXPECT_EQ(report.size, rig.debugFiles->files.at("run.es").size());

  rig.runFrames(4);
  rig.service->importFromOutput("run.es");
  EXPECT_EQ(rig.counter(), savedCounter);

  EXPECT_EQ(errorCodeOf([&] { rig.service->exportToOutput("a/b.es"); }), api::ERROR_INVALID_FILE_NAME);
  EXPECT_EQ(errorCodeOf([&] { rig.service->importFromOutput("none.es"); }), api::ERROR_FILE_NOT_FOUND);
}

}  // namespace
