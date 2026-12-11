/*
 * ------------------------------------------------------------------------
 * 名称：local-cheat-service.hpp
 * 说明：金手指服务的实现：按游戏（机型加卡带）
 *       保存金手指表，在主机装配好与每帧完成后把金手指交给主机，
 *       用检查器服务确认地址的种类、读取内存，用内存搜索帮用户找地址，支持导入与导出。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：表、冻结项与补丁项由 mutex_ 保护；任何持有 mutex_ 的地方都不调用运行服务与检查器服务
 *       （它们会等模拟线程，而模拟线程的钩子也要取 mutex_）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "contracts/cheats/cheat-codec.hpp"
#include "contracts/cheats/cheat-service.hpp"
#include "contracts/cheats/cheat-store.hpp"
#include "contracts/inspector/inspector-service.hpp"
#include "contracts/runtime/runtime-service.hpp"
#include "platform/events/event-sink.hpp"
#include "shared/memory-search/memory-search.hpp"

namespace ember::logic::cheats {

/** 金手指服务。 */
class LocalCheatService final : public contracts::cheats::CheatService {
 public:
  /**
   * 向运行服务登记主机钩子与帧钩子（后者只有本服务使用）。
   * @param enabled 总开关的初始取值。
   */
  LocalCheatService(std::shared_ptr<contracts::runtime::RuntimeService> runtime, std::shared_ptr<contracts::inspector::InspectorService> inspector, std::shared_ptr<contracts::cheats::CheatStore> store, std::shared_ptr<contracts::cheats::CheatCodec> codec,
                    std::shared_ptr<platform::EventSink> events, bool enabled);
  ~LocalCheatService() override;

  LocalCheatService(const LocalCheatService&) = delete;
  LocalCheatService& operator=(const LocalCheatService&) = delete;

  /** 总开关变了：重新把金手指交给主机，并发 cheats.changed。 */
  void setEnabled(bool enabled);

  contracts::cheats::CheatListing list() override;
  contracts::cheats::CheatEntry add(const contracts::cheats::CheatSpec& spec, bool enabled) override;
  contracts::cheats::CheatEntry update(std::uint32_t id, const contracts::cheats::CheatUpdate& change) override;
  void remove(std::uint32_t id) override;
  std::size_t clear() override;
  contracts::cheats::DecodedCheatCode decode(const std::string& code) override;
  contracts::cheats::ImportReport importFile(const std::string& path) override;
  std::size_t exportFile(const std::string& path) override;
  contracts::cheats::SearchProgress searchStart(unsigned width, bool isSigned, contracts::cheats::SearchCompare compare, std::optional<std::int64_t> value) override;
  contracts::cheats::SearchProgress searchFilter(std::uint32_t id, contracts::cheats::SearchCompare compare, std::optional<std::int64_t> value) override;
  contracts::cheats::SearchListing searchList(std::uint32_t id, std::uint32_t offset, std::uint32_t limit) override;
  void searchClose(std::uint32_t id) override;

 private:
  /** 起作用的冻结项。 */
  struct Frozen {
    std::uint16_t address{0};
    std::uint32_t value{0};
    unsigned width{1};
  };

  /** 当前运行状态对应的游戏标识；没有主机时抛出 cheats.noMachine。 */
  [[nodiscard]] std::string requireIdentity() const;
  /** 换成这个游戏的表（只在 mutex_ 里调用）：标识变了就清空并从文件读；返回表是不是换了。 */
  bool loadFor(const std::string& identity);
  /** 按总开关与各项的启用状态重新算冻结项与补丁项（只在 mutex_ 里调用）。 */
  void rebuild();
  /** 把表保存到文件，空表删除文件（只在 mutex_ 里调用）。 */
  void persist(const std::vector<contracts::cheats::CheatEntry>& list);
  /** 确认地址在主机里的种类合适：冻结只能是 RAM，补丁是 ROM 或 RAM 且主机支持补丁。 */
  void checkTargets(const contracts::cheats::CheatSpec& spec);
  /** 把现在的冻结项与补丁项立刻交给主机；没有主机或没有通电时等下次钩子。 */
  void applyNow();
  void publishChanged();

  /** 主机装配好或上电后调用：换成这个游戏的表，把补丁交给新主机（模拟线程）。 */
  void onMachine(contracts::runtime::DebugContext& context);
  /** 每帧完成后调用：把冻结项写回（模拟线程）。 */
  void onFrame(contracts::runtime::DebugContext& context);
  /** 把冻结项写回内存：读出来不一样才写，写不进去的项跳过（模拟线程）。 */
  static void writeFrozen(contracts::runtime::DebugContext& context, const std::vector<Frozen>& frozen);
  /** 把补丁项交给主机，换掉原来的（模拟线程）；主机没有补丁的能力时什么也不做。 */
  static void applyPatches(contracts::runtime::DebugContext& context, const std::vector<contracts::hardware::ReadPatch>& patches);

  std::shared_ptr<contracts::runtime::RuntimeService> runtime_;
  std::shared_ptr<contracts::inspector::InspectorService> inspector_;
  std::shared_ptr<contracts::cheats::CheatStore> store_;
  std::shared_ptr<contracts::cheats::CheatCodec> codec_;
  std::shared_ptr<platform::EventSink> events_;
  std::atomic<bool> enabled_;

  std::mutex mutex_;
  /** 表属于哪个游戏；空表示还没有载入过。 */
  std::string identity_;
  std::vector<contracts::cheats::CheatEntry> cheats_;
  std::uint32_t nextId_{1};
  /** 最近一次见到的主机序号，变了说明主机换过，搜索作废。 */
  std::uint64_t serial_{0};
  std::vector<Frozen> frozen_;
  std::vector<contracts::hardware::ReadPatch> patches_;

  /** 同时进行的内存搜索，由 searchMutex_ 保护。 */
  std::mutex searchMutex_;
  std::map<std::uint32_t, shared::search::MemorySearch> searches_;
  std::uint32_t nextSearchId_{1};
};

}  // namespace ember::logic::cheats
