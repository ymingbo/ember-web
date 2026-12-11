/*
 * ------------------------------------------------------------------------
 * 名称：json-attachment-store-test.cpp
 * 说明：接入设置文件存取的测试：文件不存在时给出默认设置、保存后读回相同、保存时创建目录、
 *       文件损坏或版本不对或内容不合格时给出默认设置并记日志、保存不到时返回失败、路径为空时什么也不做。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

#include "../support/plugin-test-support.hpp"
#include "infra/devices/json-attachment-store.hpp"

namespace {

namespace api = ember::contracts::devices;
using ember::infra::devices::JsonAttachmentStore;

api::TapeAttachmentSetting physicalSetting() {
  api::TapeAttachmentSetting setting;
  setting.source = "physical";
  setting.input = api::AudioEndpoint{"in-1", "麦克风 (集成声卡)"};
  setting.output = api::AudioEndpoint{"out-1", "扬声器 (集成声卡)"};
  return setting;
}

void writeText(const std::filesystem::path& file, const std::string& text) {
  std::filesystem::create_directories(file.parent_path());
  std::ofstream stream(file, std::ios::binary | std::ios::trunc);
  stream << text;
}

TEST(JsonAttachmentStore, AMissingFileGivesTheDefaultVirtualSetting) {
  ember::test::TempDir dir;
  JsonAttachmentStore store(dir.path() / "config" / "devices.json", nullptr);
  const auto setting = store.load();
  EXPECT_EQ(setting.source, "virtual");
  EXPECT_FALSE(setting.input.has_value());
  EXPECT_FALSE(setting.output.has_value());
}

TEST(JsonAttachmentStore, SavingCreatesTheDirectoryAndTheSettingReadsBackTheSame) {
  ember::test::TempDir dir;
  const auto file = dir.path() / "config" / "devices.json";
  JsonAttachmentStore store(file, nullptr);
  std::string failure;
  ASSERT_TRUE(store.save(physicalSetting(), failure)) << failure;
  EXPECT_TRUE(std::filesystem::exists(file));
  EXPECT_FALSE(std::filesystem::exists(file.string() + ".tmp")) << "临时文件换名后不留";
  JsonAttachmentStore reader(file, nullptr);
  const auto setting = reader.load();
  EXPECT_EQ(setting.source, "physical");
  ASSERT_TRUE(setting.input.has_value());
  EXPECT_EQ(setting.input->id, "in-1");
  EXPECT_EQ(setting.input->name, "麦克风 (集成声卡)");
  ASSERT_TRUE(setting.output.has_value());
  EXPECT_EQ(setting.output->id, "out-1");
}

TEST(JsonAttachmentStore, ABrokenFileGivesTheDefaultSettingAndIsLogged) {
  ember::test::TempDir dir;
  const auto file = dir.path() / "devices.json";
  auto errors = std::make_shared<ember::test::RecordingErrorLog>();
  JsonAttachmentStore store(file, errors);

  writeText(file, "{ 不是 JSON");
  EXPECT_EQ(store.load().source, "virtual");
  writeText(file, R"({"version": 99, "tape": {"source": "physical"}})");
  EXPECT_EQ(store.load().source, "virtual") << "版本不对";
  writeText(file, R"({"version": 1, "tape": {"source": "tape-recorder"}})");
  EXPECT_EQ(store.load().source, "virtual") << "接入方式不合格";
  writeText(file, R"({"version": 1, "tape": {"source": "physical", "input": {"id": "", "name": "x"}}})");
  EXPECT_EQ(store.load().source, "virtual") << "设备标识不合格";
  EXPECT_EQ(errors->entries.size(), 4u);
  for (const auto& entry : errors->entries) EXPECT_EQ(entry.code, "devices.fileInvalid");
}

TEST(JsonAttachmentStore, SavingFailsWhenTheDirectoryCannotBeCreated) {
  ember::test::TempDir dir;
  // 目录的位置上已经有一个同名文件：创建目录会失败
  writeText(dir.path() / "config", "占位");
  auto errors = std::make_shared<ember::test::RecordingErrorLog>();
  JsonAttachmentStore store(dir.path() / "config" / "devices.json", errors);
  std::string failure;
  EXPECT_FALSE(store.save(physicalSetting(), failure));
  EXPECT_FALSE(failure.empty());
  ASSERT_EQ(errors->entries.size(), 1u);
  EXPECT_EQ(errors->entries[0].code, "devices.saveFailed");
}

TEST(JsonAttachmentStore, AnEmptyPathLoadsTheDefaultAndSavesNothing) {
  JsonAttachmentStore store(std::filesystem::path(), nullptr);
  EXPECT_EQ(store.load().source, "virtual");
  std::string failure;
  EXPECT_TRUE(store.save(physicalSetting(), failure));
}

}  // namespace
