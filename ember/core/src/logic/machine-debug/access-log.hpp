/*
 * ------------------------------------------------------------------------
 * 名称：access-log.hpp
 * 说明：访问记录：记下哪条指令读写了哪个范围里的地址，
 *       同一条指令的同一种访问合并成一项，供“谁读写了这个变量”的研究使用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：只在模拟线程使用，不加锁；各 6502 主机型号共用。开始时清空，停止后保留到下一次开始。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <map>
#include <optional>

#include "contracts/hardware/access-probe.hpp"
#include "contracts/hardware/machine-debugger.hpp"

namespace ember::logic::machine_debug {

/** 访问记录。 */
class AccessLog {
 public:
  /** 条目数的上限。 */
  static constexpr std::uint32_t MAX_ENTRIES = 65536;

  /** 开始记录：清空已有的内容；maxEntries 取 1 到 MAX_ENTRIES，读写都不记时当作都记。 */
  void start(const contracts::hardware::AccessLogSpec& spec);

  /** 停止记录，已有的内容保留。 */
  void stop() { active_ = false; }

  [[nodiscard]] bool active() const { return active_; }

  /** 开始过一次记录（内容可以取）。 */
  [[nodiscard]] bool exists() const { return started_; }

  /** 当前正在执行的指令的地址；每条指令开始前由主机的调试部件设置。 */
  void setInstruction(std::uint16_t pc) { pc_ = pc; }

  /** 记一次总线访问；没有在记录、不在范围内或方向不记时没有效果。 */
  void onAccess(contracts::hardware::AccessKind kind, std::uint16_t address, std::uint8_t value, std::uint64_t cycles);

  /** 记录的内容，按访问次数从大到小排列。 */
  [[nodiscard]] contracts::hardware::AccessLogOutput output() const;

 private:
  bool active_{false};
  bool started_{false};
  contracts::hardware::AccessLogSpec spec_;
  std::uint16_t pc_{0};
  std::uint64_t total_{0};
  std::uint64_t dropped_{0};
  /** 键是（指令地址，是否写）合成的整数。 */
  std::map<std::uint32_t, contracts::hardware::AccessEntry> entries_;
};

}  // namespace ember::logic::machine_debug
