/*
 * ------------------------------------------------------------------------
 * 名称：machine-manager-test.cpp
 * 说明：机型服务的测试：机型清单、添加与替换 ROM（含文件校验与失败时原有的保持不变）、从目录添加、
 *       多个 ROM 版本的列出与选用、ROM 版本、移除（只取消选择）、machines.changed 事件、整机机型开机（含各种错误）、
 *       用指定文件开机（不保存、通电与硬复位沿用）与开机后的运行状态。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：用真实的运行服务、sb2000 主机与磁盘上的 ROM 存取；
 *       合成的 ROM 是不带文件头的纯 bin（复位向量指向一个原地跳转的小程序），写在临时目录里；
 *       “从目录添加”与版本的用例用仓库 ember/roms 里的真实 ROM（按内容的校验值认机型），
 *       文件不存在时跳过。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "../support/real-rom-support.hpp"
#include "../support/runtime-test-support.hpp"
#include "bootstrap/hardware/hardware-catalog.hpp"
#include "bootstrap/machines/machine-catalog.hpp"
#include "contracts/machines/machines-error.hpp"
#include "infra/machines/disk-rom-storage.hpp"
#include "logic/machines/known-roms.hpp"
#include "logic/machines/machine-manager.hpp"
#include "logic/runtime/simulation-runtime.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace api = ember::contracts::machines;
using ember::test::SyncEventSink;
using ember::test::waitFor;

/**
 * 合成的 ROM：prgUnits 个 16KB，复位向量指向 $C000，
 * 那里是一条原地跳转（32 个单位是 sb2000 的 512KB，64 个是 sb97 与裕兴的 1024KB）。
 */
std::vector<std::uint8_t> romFile(std::size_t prgUnits = 32) {
  std::vector<std::uint8_t> file(prgUnits * 16 * 1024, 0xEA);
  if (prgUnits == 32) {
    file[0x7FFC] = 0x00;
    file[0x7FFD] = 0xC0;
    file[0x4000] = 0x4C;  /* JMP $C000 */
    file[0x4001] = 0x00;
    file[0x4002] = 0xC0;
  } else if (prgUnits == 64) {
    /* sb97：第 0 页固定在 $C000，复位向量和原地跳转都在这一页。 */
    file[0x3FFC] = 0x00;
    file[0x3FFD] = 0xC0;
    file[0x0000] = 0x4C;  /* JMP $C000 */
    file[0x0001] = 0x00;
    file[0x0002] = 0xC0;
  }
  return file;
}

/** 真实的 ROM 文件；仓库里没有时为空。 */
std::vector<std::uint8_t> realRom(const std::string& name) { return ember::test::readMachineRom(name); }

/** 真实的机型服务加运行服务，ROM 保存在临时目录。 */
struct Rig {
  Rig() {
    registry = std::make_shared<ember::infra::mappers::PluginRegistry>(ember::test::fcRegistryOptions());
    ember::logic::runtime::SimulationRuntimeOptions options;
    options.machines = std::make_shared<ember::bootstrap::MachineCatalog>(std::make_shared<ember::bootstrap::hardware::StandardHardwareCatalog>());
    options.mappers = registry;
    options.frames = frames;
    options.events = events;
    options.errors = std::make_shared<ember::test::RecordingErrorLog>();
    options.framesPerSecond = 0;
    runtime = std::make_shared<ember::logic::runtime::SimulationRuntime>(std::move(options));
    storage = std::make_shared<ember::infra::machines::DiskRomStorage>(dir.path() / "roms");
    manager = std::make_unique<ember::logic::machines::MachineManager>(storage, runtime, events);
  }

  /** 把文件写到临时目录，返回路径（UTF-8）。 */
  [[nodiscard]] std::string write(const std::string& name, const std::vector<std::uint8_t>& bytes) const {
    const auto text = dir.write(name, bytes).u8string();
    return std::string(text.begin(), text.end());
  }

  /** 与 write 相同，不需要路径时用。 */
  void put(const std::string& name, const std::vector<std::uint8_t>& bytes) const { static_cast<void>(write(name, bytes)); }

  /** 临时目录里放 ROM 的子目录（UTF-8）。 */
  [[nodiscard]] std::string packDirectory() const {
    const auto text = (dir.path() / "pack").u8string();
    return std::string(text.begin(), text.end());
  }

  [[nodiscard]] api::MachineInfo find(const std::string& id) const {
    for (const auto& item : manager->list().machines) {
      if (item.id == id) return item;
    }
    throw std::runtime_error("清单里没有 " + id);
  }

  api::MachinesSetRomParams setParams(const std::string& machine, const std::string& path) const {
    api::MachinesSetRomParams params;
    params.machine = machine;
    params.path = path;
    return params;
  }

  api::MachinesSetRomsParams setRomsParams() const {
    api::MachinesSetRomsParams params;
    params.path = packDirectory();
    return params;
  }

  ember::test::TempDir dir;
  std::shared_ptr<ember::infra::mappers::PluginRegistry> registry;
  std::shared_ptr<ember::test::FrameCapture> frames = std::make_shared<ember::test::FrameCapture>();
  std::shared_ptr<SyncEventSink> events = std::make_shared<SyncEventSink>();
  std::shared_ptr<ember::logic::runtime::SimulationRuntime> runtime;
  std::shared_ptr<ember::infra::machines::DiskRomStorage> storage;
  std::unique_ptr<ember::logic::machines::MachineManager> manager;
};

/** 调用并取出错误码；没有抛出时返回空串。 */
template <typename Function>
std::string errorCodeOf(Function&& call) {
  try {
    call();
  } catch (const ember::shared::CoreError& error) {
    return error.code();
  }
  return {};
}

/** 被跳过的文件对应的原因；没有时为空串。 */
std::string skippedReason(const api::MachinesSetRomsResult& result, const std::string& fileName) {
  for (const auto& item : result.skipped) {
    if (item.fileName == fileName) return item.reason;
  }
  return {};
}

TEST(MachineManager, ListsTheSeventeenMachinesInFixedOrder) {
  Rig rig;
  const auto machines = rig.manager->list().machines;
  ASSERT_EQ(machines.size(), 19U);
  const char* ids[] = {"fc", "sb97", "sb2000", "bbg1", "bbg98", "pec9588", "pec586", "yuxingc", "yuxingd", "yuxing98", "yuxingf", "bung", "cec1", "cece", "cec2000", "apple2", "apple2plus", "apple2e", "apple2ee"};
  for (std::size_t index = 0; index < machines.size(); ++index) EXPECT_EQ(machines[index].id, ids[index]);
  EXPECT_EQ(machines[5].name, "金字塔 PEC-9588");
  EXPECT_EQ(machines[6].name, "金字塔 PEC-586(686)");
  EXPECT_EQ(machines[7].name, "裕兴 C 型");
  EXPECT_EQ(machines[8].name, "裕兴 D 型");
  EXPECT_EQ(machines[9].name, "裕兴 98 型");
  EXPECT_EQ(machines[10].name, "裕兴 F 型");
  EXPECT_EQ(machines[11].name, "邦谷");
  EXPECT_EQ(machines[12].name, "中华学习机 CEC-I");
  EXPECT_EQ(machines[13].name, "中华学习机 CEC-E");
  EXPECT_EQ(machines[14].name, "中华学习机 CEC-2000");
  EXPECT_EQ(machines[15].name, "苹果 II");
  EXPECT_EQ(machines[16].name, "苹果 II+");
  for (std::size_t index = 1; index < machines.size(); ++index) {
    EXPECT_TRUE(machines[index].needsRom) << ids[index];
    EXPECT_TRUE(machines[index].supported) << ids[index];
  }
  EXPECT_FALSE(machines[0].needsRom);
  EXPECT_TRUE(machines[0].supported);
  EXPECT_FALSE(machines[2].rom.has_value());
}

TEST(MachineManager, SettingARomKeepsItAndPublishesAChange) {
  Rig rig;
  const auto path = rig.write("SB2K_ROM.rom", romFile());
  const auto result = rig.manager->setRom(rig.setParams("sb2000", path));
  ASSERT_TRUE(result.machine.rom.has_value());
  EXPECT_EQ(result.machine.rom->fileName, "SB2K_ROM.rom");
  EXPECT_EQ(result.machine.rom->size, static_cast<std::int64_t>(512 * 1024));
  EXPECT_EQ(result.machine.rom->label, "SB2K_ROM.rom") << "认不出的 ROM 显示文件名";
  EXPECT_EQ(rig.events->count("machines.changed"), 1);
  EXPECT_EQ(rig.events->last("machines.changed")["machine"], "sb2000");
  EXPECT_TRUE(rig.find("sb2000").rom.has_value());
  EXPECT_TRUE(std::filesystem::exists(rig.dir.path() / "roms" / "sb2000" / "SB2K_ROM.rom"));
}

TEST(MachineManager, ReplacingARomKeepsTheOldFileAsAnotherVersion) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("first.rom", romFile())));
  rig.manager->setRom(rig.setParams("sb2000", rig.write("second.rom", romFile())));
  EXPECT_EQ(rig.find("sb2000").rom->fileName, "second.rom");
  EXPECT_TRUE(std::filesystem::exists(rig.dir.path() / "roms" / "sb2000" / "first.rom"));
  EXPECT_EQ(rig.events->count("machines.changed"), 2);
}

TEST(MachineManager, ListingRomsShowsEveryVersionAndMarksTheSelectedOne) {
  Rig rig;
  api::MachinesListRomsParams params;
  params.machine = "sb2000";
  EXPECT_TRUE(rig.manager->listRoms(params).versions.empty());
  rig.manager->setRom(rig.setParams("sb2000", rig.write("b.rom", romFile())));
  rig.manager->setRom(rig.setParams("sb2000", rig.write("a.rom", romFile())));
  const auto versions = rig.manager->listRoms(params).versions;
  ASSERT_EQ(versions.size(), 2U);
  EXPECT_EQ(versions[0].fileName, "a.rom") << "按文件名排序";
  EXPECT_TRUE(versions[0].selected);
  EXPECT_EQ(versions[0].size, static_cast<std::int64_t>(512 * 1024));
  EXPECT_EQ(versions[1].fileName, "b.rom");
  EXPECT_FALSE(versions[1].selected);
  params.machine = "fc";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->listRoms(params); }), api::ERROR_ROM_NOT_NEEDED);
  params.machine = "nope";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->listRoms(params); }), api::ERROR_NOT_FOUND);
}

TEST(MachineManager, SelectingAVersionOnlyChangesTheChoiceAndBootsWithIt) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("first.rom", romFile())));
  rig.manager->setRom(rig.setParams("sb2000", rig.write("second.rom", romFile())));
  api::MachinesSelectRomParams params;
  params.machine = "sb2000";
  params.fileName = "first.rom";
  const auto result = rig.manager->selectRom(params);
  EXPECT_EQ(result.machine.rom->fileName, "first.rom");
  EXPECT_EQ(rig.events->count("machines.changed"), 3);
  rig.manager->selectRom(params);
  EXPECT_EQ(rig.events->count("machines.changed"), 3) << "选择没有变化时不发事件";
  EXPECT_TRUE(std::filesystem::exists(rig.dir.path() / "roms" / "sb2000" / "second.rom"));
  api::MachinesBootParams boot;
  boot.machine = "sb2000";
  rig.manager->boot(boot);
  ASSERT_TRUE(waitFor([&] { return rig.frames->count() >= 5; }));
  EXPECT_EQ(rig.runtime->status().romLabel, "first.rom");
}

TEST(MachineManager, SelectingAVersionRejectsBadInput) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("good.rom", romFile())));
  api::MachinesSelectRomParams params;
  params.machine = "sb2000";
  params.fileName = "missing.rom";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->selectRom(params); }), api::ERROR_ROM_FILE_NOT_FOUND);
  params.fileName = "../good.rom";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->selectRom(params); }), api::ERROR_ROM_ACCESS_FAILED) << "文件名不能带路径";
  params.machine = "fc";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->selectRom(params); }), api::ERROR_ROM_NOT_NEEDED);
  params.machine = "nope";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->selectRom(params); }), api::ERROR_NOT_FOUND);
  EXPECT_EQ(rig.find("sb2000").rom->fileName, "good.rom");
}

TEST(MachineManager, OnlyRomFilesAreAcceptedAndListed) {
  Rig rig;
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb2000", rig.write("fw.bin", romFile()))); }), api::ERROR_ROM_INVALID);
  EXPECT_FALSE(rig.find("sb2000").rom.has_value());
  rig.manager->setRom(rig.setParams("sb2000", rig.write("good.ROM", romFile())));
  rig.put("roms/sb2000/old.bin", romFile());
  api::MachinesListRomsParams list;
  list.machine = "sb2000";
  const auto versions = rig.manager->listRoms(list).versions;
  ASSERT_EQ(versions.size(), 1U) << "目录里的 .bin 不列出";
  EXPECT_EQ(versions[0].fileName, "good.ROM");
  api::MachinesSelectRomParams select;
  select.machine = "sb2000";
  select.fileName = "old.bin";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->selectRom(select); }), api::ERROR_ROM_INVALID);
}

TEST(MachineManager, TheSelectionSurvivesANewStorageOverTheSameDirectory) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("one.rom", romFile())));
  rig.manager->setRom(rig.setParams("sb2000", rig.write("two.rom", romFile())));
  api::MachinesSelectRomParams params;
  params.machine = "sb2000";
  params.fileName = "one.rom";
  rig.manager->selectRom(params);
  ember::infra::machines::DiskRomStorage reopened(rig.dir.path() / "roms");
  ASSERT_TRUE(reopened.find("sb2000").has_value());
  EXPECT_EQ(reopened.find("sb2000")->fileName, "one.rom");
  EXPECT_FALSE(reopened.find("sb97").has_value());
}

TEST(MachineManager, SettingARomRejectsBadInputAndKeepsTheOldOne) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("good.rom", romFile())));
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("nope", rig.write("a.rom", romFile()))); }), api::ERROR_NOT_FOUND);
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("fc", rig.write("b.rom", romFile()))); }), api::ERROR_ROM_NOT_NEEDED);
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb97", rig.write("c.rom", romFile()))); }), api::ERROR_ROM_INVALID) << "sb97 要 1024KB，512KB 的不行";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb2000", (rig.dir.path() / "missing.rom").string())); }), api::ERROR_FILE_NOT_FOUND);
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb2000", rig.write("small.rom", romFile(16)))); }), api::ERROR_ROM_INVALID);
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb2000", rig.write("text.rom", std::vector<std::uint8_t>(100, 'x')))); }), api::ERROR_ROM_INVALID);
  auto truncated = romFile();
  truncated.resize(1000);
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb2000", rig.write("cut.rom", truncated))); }), api::ERROR_ROM_INVALID);
  EXPECT_EQ(rig.find("sb2000").rom->fileName, "good.rom") << "失败时原有的 ROM 不变";
  EXPECT_EQ(rig.events->count("machines.changed"), 1);
}

TEST(MachineManager, ARomMustBeExactlyTheMachinesSizeAndHasNoHeader) {
  Rig rig;
  auto shortFile = romFile();
  shortFile.pop_back();
  auto longFile = romFile();
  longFile.push_back(0);
  auto withHeader = romFile();
  withHeader.insert(withHeader.begin(), {'N', 'E', 'S', 0x1A, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb2000", rig.write("short.rom", shortFile))); }), api::ERROR_ROM_INVALID);
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb2000", rig.write("long.rom", longFile))); }), api::ERROR_ROM_INVALID);
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("sb2000", rig.write("header.rom", withHeader))); }), api::ERROR_ROM_INVALID) << "带 iNES 文件头的文件不再接受";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("bbg1", rig.write("wrong-machine.rom", romFile()))); }), api::ERROR_ROM_INVALID);
  EXPECT_FALSE(rig.find("sb2000").rom.has_value());
}

TEST(MachineManager, ARomBootsAndTheStatusCarriesItsLabel) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("SB2K_ROM.rom", romFile())));
  api::MachinesBootParams params;
  params.machine = "sb2000";
  rig.manager->boot(params);
  ASSERT_TRUE(waitFor([&] { return rig.frames->count() >= 5; }));
  EXPECT_EQ(rig.runtime->status().machine, "sb2000");
  EXPECT_EQ(rig.runtime->status().romLabel, "SB2K_ROM.rom");
}

TEST(MachineManager, RemovingARomIsIdempotentAndKeepsTheFiles) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("good.rom", romFile())));
  api::MachinesRemoveRomParams params;
  params.machine = "sb2000";
  EXPECT_FALSE(rig.manager->removeRom(params).machine.rom.has_value());
  EXPECT_TRUE(std::filesystem::exists(rig.dir.path() / "roms" / "sb2000" / "good.rom")) << "移除只取消选择，不删文件";
  EXPECT_EQ(rig.events->count("machines.changed"), 2);
  EXPECT_FALSE(rig.manager->removeRom(params).machine.rom.has_value());
  EXPECT_EQ(rig.events->count("machines.changed"), 2) << "没有 ROM 时没有效果，不发事件";
  params.machine = "fc";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->removeRom(params); }), api::ERROR_ROM_NOT_NEEDED);
  params.machine = "nope";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->removeRom(params); }), api::ERROR_NOT_FOUND);
}

TEST(MachineManager, BootWithRomUsesTheFileWithoutStoringItAndKeepsItAcrossPowerCycles) {
  Rig rig;
  api::MachinesBootWithRomParams params;
  params.machine = "sb2000";
  params.path = rig.write("fw.rom", romFile());
  params.powerOn = true;
  params.resume = true;
  const auto result = rig.manager->bootWithRom(params);
  EXPECT_EQ(result.machine.id, "sb2000");
  ASSERT_TRUE(waitFor([&] { return rig.frames->count() >= 5; }));
  EXPECT_EQ(rig.runtime->status().machine, "sb2000");
  EXPECT_EQ(rig.runtime->status().romLabel, "fw.rom");
  EXPECT_FALSE(rig.find("sb2000").rom.has_value()) << "不改机型选用的 ROM";
  EXPECT_FALSE(std::filesystem::exists(rig.dir.path() / "roms" / "sb2000")) << "不复制进 ROM 目录";
  EXPECT_EQ(rig.events->count("machines.changed"), 0);

  auto other = romFile();
  other[0x100] = 0x55;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("saved.rom", other)));
  rig.runtime->powerOff();
  rig.runtime->powerOn(true);
  EXPECT_EQ(rig.runtime->status().romLabel, "fw.rom") << "通电与硬复位不换用机型保存的 ROM";
}

TEST(MachineManager, BootWithRomRejectsBadInput) {
  Rig rig;
  api::MachinesBootWithRomParams params;
  params.machine = "nope";
  params.path = rig.write("a.rom", romFile());
  EXPECT_EQ(errorCodeOf([&] { rig.manager->bootWithRom(params); }), api::ERROR_NOT_FOUND);
  params.machine = "fc";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->bootWithRom(params); }), api::ERROR_CARTRIDGE_REQUIRED);
  params.machine = "sb97";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->bootWithRom(params); }), api::ERROR_ROM_INVALID) << "sb97 要 1024KB";
  params.machine = "sb2000";
  params.path = (rig.dir.path() / "missing.rom").string();
  EXPECT_EQ(errorCodeOf([&] { rig.manager->bootWithRom(params); }), api::ERROR_FILE_NOT_FOUND);
  EXPECT_EQ(rig.runtime->status().machine, std::nullopt) << "失败时没有装配主机";
}

TEST(MachineManager, BootNeedsAMachineWithARom) {
  Rig rig;
  api::MachinesBootParams params;
  params.machine = "nope";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->boot(params); }), api::ERROR_NOT_FOUND);
  params.machine = "fc";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->boot(params); }), api::ERROR_CARTRIDGE_REQUIRED);
  params.machine = "sb97";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->boot(params); }), api::ERROR_NO_ROM);
  params.machine = "sb2000";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->boot(params); }), api::ERROR_NO_ROM);
  EXPECT_EQ(rig.runtime->status().machine, std::nullopt) << "失败时没有装配主机";
}

TEST(MachineManager, ASb97RomOfOneMegabyteIsAcceptedAndBoots) {
  Rig rig;
  const auto result = rig.manager->setRom(rig.setParams("sb97", rig.write("SB97.rom", romFile(64))));
  ASSERT_TRUE(result.machine.rom.has_value());
  EXPECT_EQ(result.machine.rom->size, static_cast<std::int64_t>(1024 * 1024));
  api::MachinesBootParams params;
  params.machine = "sb97";
  const auto booted = rig.manager->boot(params);
  EXPECT_EQ(booted.machine.id, "sb97");
  ASSERT_TRUE(waitFor([&] { return rig.frames->count() >= 5; }));
  EXPECT_EQ(rig.runtime->status().machine, "sb97");
}

TEST(MachineManager, AYuxingRomOfOneMegabyteIsAcceptedAndBoots) {
  Rig rig;
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("yuxingd", rig.write("small.rom", romFile()))); }), api::ERROR_ROM_INVALID) << "裕兴要 1024KB，512KB 的不行";
  const auto result = rig.manager->setRom(rig.setParams("yuxingd", rig.write("YX.rom", romFile(64))));
  ASSERT_TRUE(result.machine.rom.has_value());
  EXPECT_EQ(result.machine.rom->size, static_cast<std::int64_t>(1024 * 1024));
  api::MachinesBootParams params;
  params.machine = "yuxingd";
  const auto booted = rig.manager->boot(params);
  EXPECT_EQ(booted.machine.id, "yuxingd");
  ASSERT_TRUE(waitFor([&] { return rig.frames->count() >= 5; }));
  EXPECT_EQ(rig.runtime->status().machine, "yuxingd");
}

TEST(MachineManager, ABungRomOf32Or128KilobytesIsAcceptedAndBoots) {
  Rig rig;
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("bung", rig.write("small.rom", romFile(1)))); }), api::ERROR_ROM_INVALID) << "邦谷要 32KB 或 128KB，16KB 的不行";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRom(rig.setParams("bung", rig.write("mid.rom", romFile(4)))); }), api::ERROR_ROM_INVALID) << "64KB 的不行";
  const auto kw = rig.manager->setRom(rig.setParams("bung", rig.write("KW.rom", romFile(8))));
  ASSERT_TRUE(kw.machine.rom.has_value());
  EXPECT_EQ(kw.machine.rom->size, static_cast<std::int64_t>(128 * 1024)) << "KW2000、KW3000 的 BIOS 是 128KB";
  const auto result = rig.manager->setRom(rig.setParams("bung", rig.write("BUNG.rom", romFile(2))));
  ASSERT_TRUE(result.machine.rom.has_value());
  EXPECT_EQ(result.machine.rom->size, static_cast<std::int64_t>(32 * 1024));
  api::MachinesBootParams params;
  params.machine = "bung";
  const auto booted = rig.manager->boot(params);
  EXPECT_EQ(booted.machine.id, "bung");
  ASSERT_TRUE(waitFor([&] { return rig.frames->count() >= 5; }));
  EXPECT_EQ(rig.runtime->status().machine, "bung");
}

TEST(MachineManager, BootRunsTheMachineWithoutACartridge) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("good.rom", romFile())));
  api::MachinesBootParams params;
  params.machine = "sb2000";
  const auto result = rig.manager->boot(params);
  EXPECT_EQ(result.machine.id, "sb2000");
  EXPECT_EQ(result.state.power, "on");
  EXPECT_EQ(result.state.mode, "running");
  ASSERT_TRUE(waitFor([&] { return rig.frames->count() >= 5; }));
  const auto status = rig.runtime->status();
  EXPECT_EQ(status.machine, "sb2000");
  EXPECT_FALSE(status.cartridge.has_value()) << "整机机型没有卡带";
  EXPECT_EQ(rig.events->count("cartridges.loaded"), 0);
  EXPECT_GE(rig.events->count("runtime.stateChanged"), 1);
  EXPECT_EQ(rig.events->last("runtime.stateChanged")["reason"], "load");
}

TEST(MachineManager, BootCanLeaveTheMachinePoweredOff) {
  Rig rig;
  rig.manager->setRom(rig.setParams("sb2000", rig.write("good.rom", romFile())));
  api::MachinesBootParams params;
  params.machine = "sb2000";
  params.powerOn = false;
  const auto result = rig.manager->boot(params);
  EXPECT_EQ(result.state.power, "off");
  EXPECT_EQ(rig.runtime->status().machine, "sb2000");
  const auto on = rig.runtime->powerOn(false);
  EXPECT_EQ(on.power, "on");
  EXPECT_EQ(on.mode, "paused");
}

TEST(KnownRoms, IdentifiesRomsByContentAndLabelsThemWithVersionOrModel) {
  using ember::logic::machines::findKnownRom;
  using ember::logic::machines::romLabel;
  const auto yuxing = findKnownRom(0x6085FEE8U);
  ASSERT_TRUE(yuxing.has_value());
  EXPECT_EQ(yuxing->machine, "yuxing98");
  EXPECT_EQ(yuxing->version, "V9.0-98");
  EXPECT_EQ(romLabel(0x6085FEE8U, "yx-v9.0-98.rom"), "V9.0-98");
  EXPECT_EQ(findKnownRom(0x6BA6BD80U)->machine, "yuxingc");
  EXPECT_EQ(findKnownRom(0x3DF65263U)->machine, "yuxingc");
  EXPECT_EQ(findKnownRom(0x2B1B969EU)->machine, "yuxingd");
  EXPECT_EQ(findKnownRom(0xA70FD0F3U)->machine, "yuxingd");
  EXPECT_EQ(findKnownRom(0x2A1E4D89U)->machine, "yuxing98");
  EXPECT_EQ(findKnownRom(0x5C6CE13EU)->machine, "yuxingf");
  EXPECT_EQ(findKnownRom(0x05F958C4U)->machine, "pec586");
  EXPECT_EQ(romLabel(0x05F958C4U, "x.rom"), "PEC-686F");
  EXPECT_EQ(findKnownRom(0xE07BD2C3U)->machine, "sb2000");
  EXPECT_EQ(romLabel(0xE07BD2C3U, "sb2000_bios.rom"), "SB2000") << "只有一种 ROM 的机型显示型号名";
  EXPECT_EQ(romLabel(0x8C8FE800U, "bbg98_bios.rom"), "98型");
  EXPECT_EQ(romLabel(0xB3D11A3CU, "bbg1_bios.rom"), "软驱一号");
  EXPECT_EQ(findKnownRom(0xC8FBEF89U)->machine, "bung");
  EXPECT_EQ(romLabel(0xC8FBEF89U, "x.rom"), "V1.0a");
  EXPECT_EQ(romLabel(0x98F2033BU, "x.rom"), "V1.5a");
  EXPECT_EQ(findKnownRom(0x9982BF45U)->machine, "bung");
  EXPECT_EQ(romLabel(0x9982BF45U, "x.rom"), "KW2000");
  EXPECT_EQ(romLabel(0xCFF8F964U, "x.rom"), "KW3000");
  EXPECT_EQ(findKnownRom(0xD6F01F26U)->machine, "cec1");
  EXPECT_EQ(findKnownRom(0x23C31D9FU)->machine, "cec1");
  EXPECT_EQ(romLabel(0xD6F01F26U, "x.rom"), "V1.21");
  EXPECT_EQ(findKnownRom(0x8F8FBB4CU)->machine, "cece");
  EXPECT_EQ(romLabel(0x8F8FBB4CU, "x.rom"), "CEC-E V1.0");
  EXPECT_EQ(findKnownRom(0x979A6ECCU)->machine, "cec2000");
  EXPECT_EQ(romLabel(0x979A6ECCU, "x.rom"), "CEC-2000 V3.0");
  EXPECT_FALSE(findKnownRom(0x12345678U).has_value());
  EXPECT_EQ(romLabel(0x12345678U, "other.rom"), "other.rom");
}

TEST(MachineManager, AddingFromADirectoryIdentifiesRomsByContent) {
  const auto sb2000 = realRom("sb2000_bios.rom");
  const auto yuxingC = realRom("yuxing_v8.0-c.rom");
  const auto yuxing90 = realRom("yuxing_v9.0-98.rom");
  const auto yuxing92 = realRom("yuxing_v9.2-98.rom");
  if (sb2000.empty() || yuxingC.empty() || yuxing90.empty() || yuxing92.empty()) GTEST_SKIP() << "没有找到 ember/roms 里的真实 ROM";
  Rig rig;
  rig.put("pack/random-name.rom", sb2000);
  rig.put("pack/yx-a.rom", yuxingC);
  rig.put("pack/yx-b.ROM", yuxing90);
  rig.put("pack/yx-c.rom", yuxing92);
  rig.put("pack/junk.rom", romFile());
  rig.put("pack/notes.txt", {1, 2, 3});
  rig.put("pack/game.nes", sb2000);
  const auto result = rig.manager->setRoms(rig.setRomsParams());
  ASSERT_EQ(result.added.size(), 3U);
  EXPECT_EQ(result.added[0].id, "sb2000");
  EXPECT_EQ(result.added[1].id, "yuxingc") << "V8.0-C 分到裕兴 C 型";
  EXPECT_EQ(result.added[1].rom->fileName, "yx-a.rom");
  EXPECT_EQ(result.added[1].rom->label, "V8.0-C");
  EXPECT_EQ(result.added[2].id, "yuxing98") << "V9.0-98 和 V9.2-98 都分到裕兴 98 型";
  EXPECT_EQ(result.added[2].rom->fileName, "yx-b.ROM") << "同一机型没有当前 ROM 时选用文件名排在最前的";
  EXPECT_EQ(result.versions, 1) << "yx-c.rom 保存为裕兴 98 型的可选版本";
  EXPECT_TRUE(std::filesystem::exists(rig.dir.path() / "roms" / "yuxing98" / "yx-c.rom"));
  EXPECT_EQ(skippedReason(result, "junk.rom"), "unrecognized");
  EXPECT_EQ(result.skipped.size(), 1U) << "txt 与 nes 不在候选里";
  EXPECT_EQ(rig.find("sb2000").rom->fileName, "random-name.rom");
  EXPECT_EQ(rig.events->count("machines.changed"), 3);
}

TEST(MachineManager, AddingFromADirectoryKeepsTheCurrentRomAndStoresTheOthersAsVersions) {
  const auto yuxing90 = realRom("yuxing_v9.0-98.rom");
  if (yuxing90.empty()) GTEST_SKIP() << "没有找到 ember/roms/yuxing_v9.0-98.rom";
  Rig rig;
  rig.manager->setRom(rig.setParams("yuxing98", rig.write("mine.rom", romFile(64))));
  rig.put("pack/yx.rom", yuxing90);
  const auto result = rig.manager->setRoms(rig.setRomsParams());
  EXPECT_TRUE(result.added.empty());
  EXPECT_EQ(result.versions, 1);
  EXPECT_TRUE(result.skipped.empty());
  EXPECT_EQ(rig.find("yuxing98").rom->fileName, "mine.rom");
  api::MachinesListRomsParams params;
  params.machine = "yuxing98";
  EXPECT_EQ(rig.manager->listRoms(params).versions.size(), 2U);
  EXPECT_EQ(rig.events->count("machines.changed"), 2);
}

TEST(MachineManager, ABootedRomCarriesItsVersionLabel) {
  const auto yuxing90 = realRom("yuxing_v9.0-98.rom");
  if (yuxing90.empty()) GTEST_SKIP() << "没有找到 ember/roms/yuxing_v9.0-98.rom";
  Rig rig;
  rig.manager->setRom(rig.setParams("yuxing98", rig.write("anything.rom", yuxing90)));
  EXPECT_EQ(rig.find("yuxing98").rom->label, "V9.0-98");
  api::MachinesBootParams params;
  params.machine = "yuxing98";
  rig.manager->boot(params);
  ASSERT_TRUE(waitFor([&] { return rig.frames->count() >= 5; }));
  EXPECT_EQ(rig.runtime->status().romLabel, "V9.0-98");
}

TEST(MachineManager, ACecRomWithTheFontChipsAfterItIsStillRecognizedByItsProgramPart) {
  const auto program = realRom("cec-v1.21.rom");
  if (program.empty()) GTEST_SKIP() << "没有找到 ember/roms/cec-v1.21.rom";
  std::vector<std::uint8_t> withFont = program;
  withFont.insert(withFont.end(), 256 * 1024, 0x5A);
  Rig rig;
  EXPECT_EQ(rig.manager->setRom(rig.setParams("cec1", rig.write("plain.rom", program))).machine.rom->label, "V1.21");
  EXPECT_EQ(rig.manager->setRom(rig.setParams("cec1", rig.write("with-font.rom", withFont))).machine.rom->label, "V1.21") << "后面接了字库，版本按前面的 64KB 认";
  api::MachinesListRomsParams list;
  list.machine = "cec1";
  for (const auto& version : rig.manager->listRoms(list).versions) EXPECT_EQ(version.label, "V1.21") << version.fileName;
  // 从目录添加时也认得出
  Rig other;
  other.put("pack/any-name.rom", withFont);
  const auto added = other.manager->setRoms(other.setRomsParams());
  ASSERT_EQ(added.added.size(), 1U);
  EXPECT_EQ(added.added[0].id, "cec1");
  EXPECT_EQ(added.added[0].rom->label, "V1.21");
}

TEST(MachineManager, AddingFromADirectoryReportsAMissingOrNonDirectoryPath) {
  Rig rig;
  api::MachinesSetRomsParams params;
  params.path = (rig.dir.path() / "nowhere").string();
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRoms(params); }), api::ERROR_FILE_NOT_FOUND);
  params.path = rig.write("file.rom", romFile());
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setRoms(params); }), api::ERROR_FILE_UNREADABLE);
  EXPECT_EQ(rig.events->count("machines.changed"), 0);
}

TEST(MachineManager, ExpansionSlotCapabilitiesAreReported) {
  Rig rig;
  const auto machines = rig.manager->list().machines;
  const auto byId = [&](const char* id) {
    for (const auto& m : machines) {
      if (m.id == id) return m;
    }
    throw std::runtime_error("no machine");
  };
  EXPECT_EQ(byId("apple2").expansionSlots, 2);
  EXPECT_TRUE(byId("apple2").z80CardAvailable);
  EXPECT_FALSE(byId("apple2").z80Card) << "默认不装";
  EXPECT_TRUE(byId("apple2plus").z80CardAvailable);
  EXPECT_TRUE(byId("apple2e").z80CardAvailable);
  EXPECT_TRUE(byId("apple2ee").z80CardAvailable);
  EXPECT_TRUE(byId("cec1").z80CardAvailable);
  EXPECT_EQ(byId("cec1").expansionSlots, 2);
  for (const char* id : {"apple2", "apple2plus", "apple2e", "apple2ee", "cec1", "cece", "cec2000"}) {
    EXPECT_TRUE(byId(id).ramCard128Available) << id;
    EXPECT_FALSE(byId(id).ramCard128) << id << " 默认不装";
  }
  EXPECT_FALSE(byId("pec9588").ramCard128Available);
  EXPECT_FALSE(byId("sb2000").ramCard128Available);
  EXPECT_EQ(byId("pec9588").expansionSlots, 2);
  EXPECT_FALSE(byId("pec9588").z80CardAvailable);
  EXPECT_EQ(byId("pec586").expansionSlots, 0);
  EXPECT_EQ(byId("fc").expansionSlots, 0);
  EXPECT_FALSE(byId("sb2000").z80CardAvailable);
}

TEST(MachineManager, OnlyTheDisk2MachinesHaveASecondFloppy) {
  Rig rig;
  for (const auto& machine : rig.manager->list().machines) {
    const bool expected = machine.id == "apple2" || machine.id == "apple2plus" || machine.id == "apple2e" || machine.id == "apple2ee" || machine.id == "cec1" || machine.id == "cece" || machine.id == "cec2000";
    EXPECT_EQ(machine.secondFloppy, expected) << machine.id;
  }
}

TEST(MachineManager, InstallingZ80CardIsRememberedPerMachine) {
  Rig rig;
  api::MachinesSetCardParams params;
  params.machine = "apple2plus";
  params.card = "z80";
  params.installed = true;
  const auto result = rig.manager->setCard(params);
  EXPECT_TRUE(result.machine.z80Card);
  EXPECT_EQ(rig.events->count("machines.changed"), 1);
  EXPECT_TRUE(rig.find("apple2plus").z80Card);
  EXPECT_FALSE(rig.find("apple2").z80Card) << "每个机型各自记住";
  params.installed = false;
  EXPECT_FALSE(rig.manager->setCard(params).machine.z80Card);
}

TEST(MachineManager, InstallingRamCard128IsRememberedPerMachineAndIndependentOfTheZ80Card) {
  Rig rig;
  api::MachinesSetCardParams params;
  params.machine = "cec1";
  params.card = "ram128";
  params.installed = true;
  const auto result = rig.manager->setCard(params);
  EXPECT_TRUE(result.machine.ramCard128);
  EXPECT_FALSE(result.machine.z80Card) << "两张卡各自记住";
  EXPECT_EQ(rig.events->count("machines.changed"), 1);
  EXPECT_FALSE(rig.find("apple2").ramCard128) << "每个机型各自记住";
  params.installed = false;
  EXPECT_FALSE(rig.manager->setCard(params).machine.ramCard128);
}

TEST(MachineManager, InstallingZ80CardOnAMachineWithoutItIsRejected) {
  Rig rig;
  api::MachinesSetCardParams params;
  params.machine = "pec9588";
  params.card = "z80";
  params.installed = true;
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setCard(params); }), api::ERROR_CARD_UNSUPPORTED);
  params.card = "ram128";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setCard(params); }), api::ERROR_CARD_UNSUPPORTED);
  params.machine = "nope";
  EXPECT_EQ(errorCodeOf([&] { rig.manager->setCard(params); }), api::ERROR_NOT_FOUND);
}

}  /* namespace */
