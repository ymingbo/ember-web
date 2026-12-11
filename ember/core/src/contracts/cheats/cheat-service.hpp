/*
 * ------------------------------------------------------------------------
 * 名称：cheat-service.hpp
 * 说明：cheats 契约：金手指服务：一个游戏（机型加卡带）一张金手指表，增删改、解码金手指码、
 *       内存搜索、从文件导入与导出；表保存在用户数据目录，同一个游戏再开机时自动恢复。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：可在任意线程调用，实际访问由模拟线程完成；错误码见 cheat-error.hpp。
 *       冻结类每帧完成后把 RAM 地址写回，补丁类在读到地址时换值；总开关关着时都不起作用。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "shared/memory-search/memory-search.hpp"

namespace ember::contracts::cheats {

/** 一个游戏最多的金手指数。 */
inline constexpr std::size_t CHEAT_LIMIT = 64;
/** 同时进行的内存搜索数。 */
inline constexpr std::size_t SEARCH_LIMIT = 4;

/** 金手指的种类。 */
enum class CheatKind : std::uint8_t {
  /** 冻结：每帧完成后把 CPU 总线上这个 RAM 地址写回这个值。 */
  Freeze,
  /** 补丁：读到这个地址时换成这个值（Game Genie 类）。 */
  Patch
};

/** 一项金手指的内容。 */
struct CheatSpec {
  CheatKind kind{CheatKind::Freeze};
  /** CPU 总线上的地址。 */
  std::uint16_t address{0};
  /** 写回或替换成的值；多字节按低位在前存放。 */
  std::uint32_t value{0};
  /** 值占几个字节：1、2、4；补丁只能是 1。 */
  unsigned width{1};
  /** 只对补丁有效：设备本来的值等于它才替换。 */
  std::optional<std::uint8_t> compare;
  /** 名称，可以为空。 */
  std::string name;
  /** 原始的金手指码，可以为空，只用来显示。 */
  std::string code;
};

/** 一项金手指。 */
struct CheatEntry {
  /** 编号：这次运行里有效，载入表时重新编。 */
  std::uint32_t id{0};
  CheatSpec spec;
  bool enabled{true};
};

/** 金手指码解码的结果。 */
struct DecodedCheatCode {
  CheatKind kind{CheatKind::Patch};
  std::uint16_t address{0};
  std::uint32_t value{0};
  unsigned width{1};
  std::optional<std::uint8_t> compare;
};

/** 现在这个游戏的金手指表。 */
struct CheatListing {
  /** 有没有主机；没有时 cheats 为空。 */
  bool available{false};
  /** 主机有没有通电；没有通电时不能添加金手指，也不能搜索。 */
  bool powered{false};
  /** 总开关。 */
  bool enabled{true};
  std::vector<CheatEntry> cheats;
};

/** 修改一项金手指：给出的项才改。 */
struct CheatUpdate {
  std::optional<bool> enabled;
  std::optional<std::string> name;
  std::optional<std::uint32_t> value;
  std::optional<unsigned> width;
};

/** 导入的结果。 */
struct ImportReport {
  std::size_t added{0};
  std::size_t skipped{0};
};

/** 内存搜索的类型，定义在 shared，检查器模块共用。 */
using SearchCompare = shared::search::SearchCompare;
using SearchProgress = shared::search::SearchProgress;
using SearchHit = shared::search::SearchHit;

/** 符合条件的地址列表。 */
struct SearchListing {
  SearchProgress status;
  std::vector<SearchHit> matches;
};

/** 金手指服务。 */
class CheatService {
 public:
  virtual ~CheatService() = default;

  /** 现在这个游戏的金手指表；没有主机时 available 为 false。 */
  virtual CheatListing list() = 0;

  /**
   * 添加金手指并保存。冻结只能用于 RAM 地址；补丁用于 ROM 或 RAM 地址。
   * @throws shared::CoreError cheats.noMachine、cheats.notPowered、cheats.unsupported、
   *   cheats.invalidCheat、cheats.cheatLimit、cheats.fileFailed。
   */
  virtual CheatEntry add(const CheatSpec& spec, bool enabled) = 0;

  /**
   * 修改一项金手指并保存。
   * @throws shared::CoreError cheats.noMachine、
   *   cheats.noCheat、cheats.invalidCheat、cheats.fileFailed。
   */
  virtual CheatEntry update(std::uint32_t id, const CheatUpdate& change) = 0;

  /**
   * 删除一项金手指并保存。@throws shared::CoreError cheats.noMachine、
   * cheats.noCheat、cheats.fileFailed。
   */
  virtual void remove(std::uint32_t id) = 0;

  /**
   * 删除全部金手指并保存，返回删除的个数。
   * @throws shared::CoreError cheats.noMachine、cheats.fileFailed。
   */
  virtual std::size_t clear() = 0;

  /** 解码金手指码，不需要主机。@throws shared::CoreError cheats.invalidCode。 */
  virtual DecodedCheatCode decode(const std::string& code) = 0;

  /**
   * 从文件追加金手指：Ember 的金手指文件（JSON），或文本清单（每行一个码，码后面可以跟名称）。
   * @throws shared::CoreError cheats.noMachine、cheats.invalidFile、cheats.fileFailed。
   */
  virtual ImportReport importFile(const std::string& path) = 0;

  /**
   * 把这个游戏的金手指导出成文件，返回导出的个数。
   * @throws shared::CoreError cheats.noMachine、cheats.fileFailed。
   */
  virtual std::size_t exportFile(const std::string& path) = 0;

  /**
   * 开始一次内存搜索：读一份 RAM 的快照（镜像地址只算一个）；
   * compare 不是 Any 时按给定的值再筛一遍（只能用与值比较的方式）。
   * @throws shared::CoreError cheats.noMachine、cheats.notPowered、cheats.unsupported、
   *   cheats.invalidSearch、cheats.searchLimit。
   */
  virtual SearchProgress searchStart(unsigned width, bool isSigned, SearchCompare compare, std::optional<std::int64_t> value) = 0;

  /**
   * 重新读一份快照，按 compare 筛掉不符合的地址，再把这份快照当作“上一次”。
   * @throws shared::CoreError cheats.noSearch、
   *   cheats.invalidSearch、cheats.noMachine、cheats.notPowered。
   */
  virtual SearchProgress searchFilter(std::uint32_t id, SearchCompare compare, std::optional<std::int64_t> value) = 0;

  /**
   * 列出还符合条件的地址（按地址升序，从第 offset 个起最多 limit 个）。
   * @throws shared::CoreError cheats.noSearch。
   */
  virtual SearchListing searchList(std::uint32_t id, std::uint32_t offset, std::uint32_t limit) = 0;

  /** 结束一次搜索并释放它的快照。@throws shared::CoreError cheats.noSearch。 */
  virtual void searchClose(std::uint32_t id) = 0;
};

}  // namespace ember::contracts::cheats
