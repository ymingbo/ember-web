/*
 * ------------------------------------------------------------------------
 * 名称：cheats-test.cpp
 * 说明：金手指服务的端到端测试：经进程内核心的 cheats.* 请求，用真实的 NES 主机检查冻结每帧写回、
 *       补丁改读、总开关、按游戏保存与恢复、参数检查、增删改、内存搜索、导入与导出。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：测试程序从 $8000 开始：LDA #$42、STA $10、
 *       LDX #5、INX、JMP $8006（循环）；暂停在第一条指令之前。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "../support/runtime-test-support.hpp"
#include "bootstrap/core.hpp"

namespace {

using ember::bootstrap::Core;
using nlohmann::json;

struct Reply {
  bool ok = false;
  json payload;
};

Reply call(Core& core, const std::string& name, const json& params = json::object()) {
  static int counter = 0;
  std::promise<Reply> promise;
  auto future = promise.get_future();
  core.request("c" + std::to_string(++counter), name, params.dump(), [&promise](bool ok, std::string payload) { promise.set_value({ok, json::parse(payload)}); });
  if (future.wait_for(std::chrono::seconds(20)) != std::future_status::ready) throw std::runtime_error("请求超时");
  return future.get();
}

/** 游戏 A：LDA #$42、STA $10、LDX #5、INX、JMP $8006（循环）。 */
std::vector<std::uint8_t> programA() { return {0xA9, 0x42, 0x85, 0x10, 0xA2, 0x05, 0xE8, 0x4C, 0x06, 0x80}; }

/** 游戏 B：LDA #$01、STA $11、JMP $8000（循环），内容与 A 不同，所以是另一个游戏。 */
std::vector<std::uint8_t> programB() { return {0xA9, 0x01, 0x85, 0x11, 0x4C, 0x00, 0x80}; }

std::string pathText(const std::filesystem::path& path) {
  const auto text = path.u8string();
  return std::string(text.begin(), text.end());
}

class CheatsTest : public testing::Test {
 protected:
  void SetUp() override {
    root_ = std::filesystem::temp_directory_path() / ("ember-cheats-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root_ / "bundled");
    writeFile(root_ / "a.nes", ember::test::makeInesFile(programA()));
    writeFile(root_ / "b.nes", ember::test::makeInesFile(programB()));
    writeFile(root_ / "bundled" / "nrom.emap", ember::test::officialPluginPackage("nrom"));
  }
  void TearDown() override {
    std::error_code error;
    std::filesystem::remove_all(root_, error);
  }

  static void writeFile(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) { std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())); }

  void start(Core& core) {
    const json options{{"userDataPath", pathText(root_ / "data")}, {"appVersion", "1.0.0"}, {"workerCount", 2}, {"bundledPluginsPath", pathText(root_ / "bundled")}};
    core.setEventHandler([this](const std::string& name, const std::string& payload) {
      std::lock_guard lock(mutex_);
      events_.push_back({{"name", name}, {"data", json::parse(payload)}});
    });
    static_cast<void>(core.start(options.dump()));
  }

  /** 装入卡带并上电，保持暂停：PC 在 $8000，还没有执行任何指令。 */
  void load(Core& core, const char* file) {
    ASSERT_TRUE(call(core, "cartridges.load", {{"path", pathText(root_ / file)}, {"powerOn", true}, {"resume", false}}).ok);
  }

  static std::uint8_t byteAt(Core& core, int address) {
    const auto reply = call(core, "inspector.readMemory", {{"space", "cpu"}, {"address", address}, {"length", 1}});
    return reply.payload["data"].at("bytes").get<std::vector<std::uint8_t>>().at(0);
  }

  static void setByte(Core& core, int address, int value) { ASSERT_TRUE(call(core, "inspector.writeMemory", {{"space", "cpu"}, {"address", address}, {"bytes", json::array({value})}}).ok); }

  static void runOneFrame(Core& core) { ASSERT_TRUE(call(core, "runtime.run", {{"frames", 1}, {"wait", true}}).ok); }

  static json listOf(Core& core) { return call(core, "cheats.list").payload; }

  static Reply addFreeze(Core& core, int address, int value, json extra = json::object()) {
    json params{{"kind", "freeze"}, {"address", address}, {"value", value}};
    params.update(extra);
    return call(core, "cheats.add", params);
  }

  [[nodiscard]] std::size_t eventCount(const std::string& name) {
    std::lock_guard lock(mutex_);
    std::size_t count = 0;
    for (const auto& event : events_) count += event["name"] == name ? 1 : 0;
    return count;
  }

  std::filesystem::path root_;
  std::mutex mutex_;
  std::vector<json> events_;
};

TEST_F(CheatsTest, WithoutAMachineThereIsNothingToShowAndNothingCanBeAdded) {
  Core core;
  start(core);
  const json listing = listOf(core);
  EXPECT_FALSE(listing["available"].get<bool>());
  EXPECT_TRUE(listing["enabled"].get<bool>());
  EXPECT_EQ(listing["limit"], 64);
  EXPECT_TRUE(listing["cheats"].empty());
  EXPECT_EQ(addFreeze(core, 0x10, 9).payload["code"], "cheats.noMachine");
  EXPECT_EQ(call(core, "cheats.clear").payload["code"], "cheats.noMachine");
  EXPECT_EQ(call(core, "cheats.searchStart").payload["code"], "cheats.noMachine");
  core.stop();
}

TEST_F(CheatsTest, AFreezeIsWrittenBackAtOnceAndAfterEveryFrame) {
  Core core;
  start(core);
  load(core, "a.nes");
  const auto added = addFreeze(core, 0x10, 0x99, {{"name", "生命"}});
  ASSERT_TRUE(added.ok) << added.payload.dump();
  EXPECT_EQ(added.payload["cheat"]["width"], 1);
  EXPECT_EQ(added.payload["cheat"]["name"], "生命");
  EXPECT_TRUE(added.payload["cheat"]["enabled"].get<bool>());
  // 添加时就写进内存，不用等帧。
  EXPECT_EQ(byteAt(core, 0x10), 0x99);
  EXPECT_TRUE(ember::test::waitFor([&] { return eventCount("cheats.changed") >= 1; }));

  setByte(core, 0x10, 0);
  runOneFrame(core);
  // 游戏把 $10 写成 $42，帧完成后冻结又把它写回。
  EXPECT_EQ(byteAt(core, 0x10), 0x99);
  core.stop();
}

TEST_F(CheatsTest, AWideFreezeWritesTheBytesLowFirst) {
  Core core;
  start(core);
  load(core, "a.nes");
  ASSERT_TRUE(call(core, "cheats.add", {{"kind", "freeze"}, {"address", 0x20}, {"value", 0x1234}, {"width", 2}}).ok);
  EXPECT_EQ(byteAt(core, 0x20), 0x34);
  EXPECT_EQ(byteAt(core, 0x21), 0x12);
  core.stop();
}

TEST_F(CheatsTest, APatchChangesWhatTheCpuReadsFromTheVeryFirstInstruction) {
  Core core;
  start(core);
  load(core, "a.nes");
  // 原来 $8001 是 LDA #$42 的立即数；原值是 $42 才换成 $77。
  const auto added = call(core, "cheats.add", {{"code", "8001?42:77"}});
  ASSERT_TRUE(added.ok) << added.payload.dump();
  EXPECT_EQ(added.payload["cheat"]["kind"], "patch");
  EXPECT_EQ(added.payload["cheat"]["compare"], 0x42);
  runOneFrame(core);
  EXPECT_EQ(byteAt(core, 0x10), 0x77);
  core.stop();
}

TEST_F(CheatsTest, APatchWhoseCompareValueDoesNotMatchIsNotApplied) {
  Core core;
  start(core);
  load(core, "a.nes");
  ASSERT_TRUE(call(core, "cheats.add", {{"code", "8001?43:77"}}).ok);
  runOneFrame(core);
  EXPECT_EQ(byteAt(core, 0x10), 0x42);
  core.stop();
}

TEST_F(CheatsTest, TheMasterSwitchStopsEveryCheatWithoutChangingTheTable) {
  Core core;
  start(core);
  load(core, "a.nes");
  ASSERT_TRUE(addFreeze(core, 0x10, 0x99).ok);
  ASSERT_TRUE(call(core, "cheats.add", {{"code", "8001?42:77"}}).ok);
  ASSERT_TRUE(call(core, "preferences.set", {{"id", "cheats.enabled"}, {"value", false}}).ok);
  const json off = listOf(core);
  EXPECT_FALSE(off["enabled"].get<bool>());
  EXPECT_EQ(off["cheats"].size(), 2u);

  setByte(core, 0x10, 0);
  runOneFrame(core);
  EXPECT_EQ(byteAt(core, 0x10), 0x42);

  ASSERT_TRUE(call(core, "preferences.set", {{"id", "cheats.enabled"}, {"value", true}}).ok);
  EXPECT_TRUE(listOf(core)["enabled"].get<bool>());
  core.stop();
}

TEST_F(CheatsTest, TheTableIsKeptPerGameAndComesBackWhenTheGameIsLoadedAgainEvenAfterARestart) {
  {
    Core core;
    start(core);
    load(core, "a.nes");
    ASSERT_TRUE(call(core, "cheats.add", {{"code", "8001?42:77"}, {"name", "补丁"}}).ok);
    ASSERT_TRUE(addFreeze(core, 0x30, 5).ok);
    ASSERT_EQ(listOf(core)["cheats"].size(), 2u);

    // 另一个游戏有自己的表。
    load(core, "b.nes");
    EXPECT_TRUE(listOf(core)["cheats"].empty());
    ASSERT_TRUE(addFreeze(core, 0x31, 6).ok);
    load(core, "a.nes");
    EXPECT_EQ(listOf(core)["cheats"].size(), 2u);
    core.stop();
  }
  const auto files = std::distance(std::filesystem::directory_iterator(root_ / "data" / "config" / "cheats"), std::filesystem::directory_iterator{});
  EXPECT_EQ(files, 2);

  Core core;
  start(core);
  load(core, "a.nes");
  const json listing = listOf(core);
  ASSERT_EQ(listing["cheats"].size(), 2u);
  EXPECT_EQ(listing["cheats"][0]["name"], "补丁");
  EXPECT_EQ(listing["cheats"][0]["code"], "8001?42:77");
  // 重新开机后新主机也带着补丁，从第一条指令就生效。
  runOneFrame(core);
  EXPECT_EQ(byteAt(core, 0x10), 0x77);
  EXPECT_EQ(byteAt(core, 0x30), 5);
  core.stop();
}

TEST_F(CheatsTest, BadCheatsAreRefusedAndTheLimitIsEnforced) {
  Core core;
  start(core);
  load(core, "a.nes");
  // 冻结只能用于 RAM：$8000 是 ROM，$2000 是寄存器。
  EXPECT_EQ(addFreeze(core, 0x8000, 1).payload["code"], "cheats.invalidCheat");
  EXPECT_EQ(addFreeze(core, 0x2000, 1).payload["code"], "cheats.invalidCheat");
  // 两个字节的冻结第二个字节也要在 RAM 里。
  EXPECT_EQ(call(core, "cheats.add", {{"kind", "freeze"}, {"address", 0x1FFF}, {"value", 1}, {"width", 2}}).payload["code"], "cheats.invalidCheat");
  // 字节数、值的范围、比较值。
  EXPECT_EQ(call(core, "cheats.add", {{"kind", "freeze"}, {"address", 0x10}, {"value", 1}, {"width", 3}}).payload["code"], "cheats.invalidCheat");
  EXPECT_EQ(addFreeze(core, 0x10, 256).payload["code"], "cheats.invalidCheat");
  EXPECT_EQ(addFreeze(core, 0x10, 1, {{"compare", 1}}).payload["code"], "cheats.invalidCheat");
  EXPECT_EQ(call(core, "cheats.add", {{"kind", "patch"}, {"address", 0x2000}, {"value", 1}}).payload["code"], "cheats.invalidCheat");
  // 给了 code 就不能再给别的字段，也没有 address 与 value 时不行。
  EXPECT_EQ(call(core, "cheats.add", {{"code", "GOSSIP"}, {"value", 1}}).payload["code"], "cheats.invalidCheat");
  EXPECT_EQ(call(core, "cheats.add", {{"kind", "freeze"}}).payload["code"], "cheats.invalidCheat");
  EXPECT_EQ(call(core, "cheats.add", {{"code", "ZZZ"}}).payload["code"], "cheats.invalidCode");
  EXPECT_TRUE(listOf(core)["cheats"].empty());

  for (int index = 0; index < 64; ++index) ASSERT_TRUE(addFreeze(core, index, 1).ok) << index;
  EXPECT_EQ(addFreeze(core, 64, 1).payload["code"], "cheats.cheatLimit");
  EXPECT_EQ(listOf(core)["cheats"].size(), 64u);
  core.stop();
}

TEST_F(CheatsTest, AddingNeedsAPoweredMachineButTheTableCanStillBeRead) {
  Core core;
  start(core);
  load(core, "a.nes");
  ASSERT_TRUE(addFreeze(core, 0x10, 9).ok);
  ASSERT_TRUE(call(core, "runtime.powerOff").ok);
  const json listing = listOf(core);
  EXPECT_TRUE(listing["available"].get<bool>());
  EXPECT_FALSE(listing["powered"].get<bool>());
  EXPECT_EQ(listing["cheats"].size(), 1u);
  EXPECT_EQ(addFreeze(core, 0x11, 9).payload["code"], "cheats.notPowered");
  // 改启用状态不用通电，下次上电时生效。
  const auto toggled = call(core, "cheats.update", {{"id", listing["cheats"][0]["id"]}, {"enabled", false}});
  ASSERT_TRUE(toggled.ok) << toggled.payload.dump();
  EXPECT_FALSE(toggled.payload["cheat"]["enabled"].get<bool>());
  core.stop();
}

TEST_F(CheatsTest, UpdatingRemovingAndClearing) {
  Core core;
  start(core);
  load(core, "a.nes");
  const int freezeId = addFreeze(core, 0x10, 1).payload["cheat"]["id"];
  const int patchId = call(core, "cheats.add", {{"code", "8001?42:77"}}).payload["cheat"]["id"];

  const auto renamed = call(core, "cheats.update", {{"id", freezeId}, {"name", "金钱"}, {"value", 0x1234}, {"width", 2}});
  ASSERT_TRUE(renamed.ok) << renamed.payload.dump();
  EXPECT_EQ(renamed.payload["cheat"]["name"], "金钱");
  EXPECT_EQ(renamed.payload["cheat"]["value"], 0x1234);
  EXPECT_EQ(renamed.payload["cheat"]["width"], 2);
  EXPECT_EQ(byteAt(core, 0x11), 0x12);

  // 补丁只能改名与启用状态；改后的值不合格也不会留下。
  EXPECT_EQ(call(core, "cheats.update", {{"id", patchId}, {"value", 1}}).payload["code"], "cheats.invalidCheat");
  EXPECT_EQ(call(core, "cheats.update", {{"id", freezeId}, {"value", 0x1FFFF}}).payload["code"], "cheats.invalidCheat");
  EXPECT_EQ(call(core, "cheats.update", {{"id", 999}, {"enabled", false}}).payload["code"], "cheats.noCheat");
  EXPECT_EQ(call(core, "cheats.update", {{"id", freezeId}, {"width", 4}}).ok, true);

  ASSERT_TRUE(call(core, "cheats.remove", {{"id", patchId}}).ok);
  EXPECT_EQ(call(core, "cheats.remove", {{"id", patchId}}).payload["code"], "cheats.noCheat");
  EXPECT_EQ(listOf(core)["cheats"].size(), 1u);
  EXPECT_EQ(call(core, "cheats.clear").payload["removed"], 1);
  EXPECT_TRUE(listOf(core)["cheats"].empty());
  EXPECT_EQ(call(core, "cheats.clear").payload["removed"], 0);
  // 删光之后文件也删掉了。
  EXPECT_FALSE(std::filesystem::exists(root_ / "data" / "config" / "cheats") && std::filesystem::directory_iterator(root_ / "data" / "config" / "cheats") != std::filesystem::directory_iterator{});
  core.stop();
}

TEST_F(CheatsTest, CodesAreDecodedWithoutAMachine) {
  Core core;
  start(core);
  const auto genie = call(core, "cheats.decode", {{"code", "GOSSIP"}});
  ASSERT_TRUE(genie.ok);
  EXPECT_EQ(genie.payload["kind"], "patch");
  EXPECT_EQ(genie.payload["address"], 0xD1DD);
  EXPECT_EQ(genie.payload["value"], 0x14);
  EXPECT_FALSE(genie.payload.contains("compare"));

  const auto raw = call(core, "cheats.decode", {{"code", "0075:0063"}});
  ASSERT_TRUE(raw.ok);
  EXPECT_EQ(raw.payload["kind"], "freeze");
  EXPECT_EQ(raw.payload["width"], 2);

  EXPECT_EQ(call(core, "cheats.decode", {{"code", "nope"}}).payload["code"], "cheats.invalidCode");
  core.stop();
}

TEST_F(CheatsTest, SearchListsEachRamCellOnceAndFollowsTheChanges) {
  Core core;
  start(core);
  load(core, "a.nes");
  ASSERT_TRUE(call(core, "runtime.step", {{"unit", "instruction"}, {"count", 2}}).ok);

  // $10 是 $42，RAM 的镜像（$0810、$1010、$1810）不算另外的地址。
  const auto started = call(core, "cheats.searchStart", {{"compare", "equal"}, {"value", 0x42}});
  ASSERT_TRUE(started.ok) << started.payload.dump();
  const int id = started.payload["search"]["id"];
  EXPECT_EQ(started.payload["search"]["count"], 1);
  const auto listed = call(core, "cheats.searchList", {{"id", id}});
  ASSERT_EQ(listed.payload["matches"].size(), 1u);
  EXPECT_EQ(listed.payload["matches"][0]["address"], 0x10);

  setByte(core, 0x10, 0x43);
  const auto changed = call(core, "cheats.searchFilter", {{"id", id}, {"compare", "changed"}});
  ASSERT_TRUE(changed.ok) << changed.payload.dump();
  EXPECT_EQ(changed.payload["search"]["count"], 1);
  const auto after = call(core, "cheats.searchList", {{"id", id}});
  EXPECT_EQ(after.payload["matches"][0]["value"], 0x43);
  EXPECT_EQ(after.payload["matches"][0]["previous"], 0x42);

  EXPECT_EQ(call(core, "cheats.searchFilter", {{"id", id}, {"compare", "equal"}}).payload["code"], "cheats.invalidSearch");
  ASSERT_TRUE(call(core, "cheats.searchClose", {{"id", id}}).ok);
  EXPECT_EQ(call(core, "cheats.searchList", {{"id", id}}).payload["code"], "cheats.noSearch");
  EXPECT_EQ(call(core, "cheats.searchClose", {{"id", id}}).payload["code"], "cheats.noSearch");
  core.stop();
}

TEST_F(CheatsTest, SearchesAreLimitedAndFirstSearchCannotCompareWithThePreviousSnapshot) {
  Core core;
  start(core);
  load(core, "a.nes");
  EXPECT_EQ(call(core, "cheats.searchStart", {{"compare", "changed"}}).payload["code"], "cheats.invalidSearch");
  EXPECT_EQ(call(core, "cheats.searchStart", {{"compare", "equal"}}).payload["code"], "cheats.invalidSearch");
  for (int index = 0; index < 4; ++index) ASSERT_TRUE(call(core, "cheats.searchStart").ok) << index;
  EXPECT_EQ(call(core, "cheats.searchStart").payload["code"], "cheats.searchLimit");
  core.stop();
}

TEST_F(CheatsTest, ExportAndImportRoundTripAndATextListIsAccepted) {
  Core core;
  start(core);
  load(core, "a.nes");
  ASSERT_TRUE(addFreeze(core, 0x10, 7, {{"name", "生命"}}).ok);
  ASSERT_TRUE(call(core, "cheats.add", {{"code", "8001?42:77"}, {"enabled", false}}).ok);

  const std::string exported = pathText(root_ / "out" / "cheats.json");
  const auto exportReply = call(core, "cheats.exportFile", {{"path", exported}});
  ASSERT_TRUE(exportReply.ok) << exportReply.payload.dump();
  EXPECT_EQ(exportReply.payload["count"], 2);

  // 同一个游戏再导入，相同的都跳过。
  const auto again = call(core, "cheats.importFile", {{"path", exported}});
  ASSERT_TRUE(again.ok) << again.payload.dump();
  EXPECT_EQ(again.payload["added"], 0);
  EXPECT_EQ(again.payload["skipped"], 2);

  // 清空后导入，内容与启用状态都回来。
  ASSERT_TRUE(call(core, "cheats.clear").ok);
  const auto restored = call(core, "cheats.importFile", {{"path", exported}});
  EXPECT_EQ(restored.payload["added"], 2);
  const json listing = listOf(core);
  ASSERT_EQ(listing["cheats"].size(), 2u);
  EXPECT_EQ(listing["cheats"][0]["name"], "生命");
  EXPECT_FALSE(listing["cheats"][1]["enabled"].get<bool>());

  // 文本清单：一行一个码，注释与不认识的行跳过。
  const auto listPath = root_ / "out" / "list.txt";
  std::ofstream(listPath, std::ios::binary) << "# 清单\n0011:05 蓝\n0011:05 重复\nbad line\n";
  const auto text = call(core, "cheats.importFile", {{"path", pathText(listPath)}});
  ASSERT_TRUE(text.ok) << text.payload.dump();
  EXPECT_EQ(text.payload["added"], 1);
  EXPECT_EQ(text.payload["skipped"], 2);
  EXPECT_EQ(listOf(core)["cheats"].size(), 3u);

  // 不是金手指文件的内容。
  const auto junk = root_ / "out" / "junk.json";
  std::ofstream(junk, std::ios::binary) << R"({"hello":1})";
  EXPECT_EQ(call(core, "cheats.importFile", {{"path", pathText(junk)}}).payload["code"], "cheats.invalidFile");
  const auto nothing = root_ / "out" / "nothing.txt";
  std::ofstream(nothing, std::ios::binary) << "bad\n";
  EXPECT_EQ(call(core, "cheats.importFile", {{"path", pathText(nothing)}}).payload["code"], "cheats.invalidFile");
  EXPECT_EQ(call(core, "cheats.importFile", {{"path", pathText(root_ / "missing.txt")}}).payload["code"], "cheats.fileFailed");
  core.stop();
}

}  // namespace
