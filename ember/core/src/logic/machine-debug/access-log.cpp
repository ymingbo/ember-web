/*
 * ------------------------------------------------------------------------
 * 名称：access-log.cpp
 * 说明：访问记录的实现，见 access-log.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "logic/machine-debug/access-log.hpp"

#include <algorithm>

namespace ember::logic::machine_debug {

namespace hw = contracts::hardware;

void AccessLog::start(const hw::AccessLogSpec& spec) {
  spec_ = spec;
  if (!spec_.reads && !spec_.writes) spec_.reads = spec_.writes = true;
  spec_.maxEntries = std::clamp<std::uint32_t>(spec_.maxEntries, 1, MAX_ENTRIES);
  if (spec_.first > spec_.last) std::swap(spec_.first, spec_.last);
  entries_.clear();
  total_ = 0;
  dropped_ = 0;
  active_ = true;
  started_ = true;
}

void AccessLog::onAccess(hw::AccessKind kind, std::uint16_t address, std::uint8_t value, std::uint64_t cycles) {
  if (!active_ || address < spec_.first || address > spec_.last) return;
  const bool write = kind == hw::AccessKind::Write;
  if (write ? !spec_.writes : !spec_.reads) return;
  ++total_;
  const std::uint32_t key = (static_cast<std::uint32_t>(pc_) << 1) | (write ? 1U : 0U);
  auto found = entries_.find(key);
  if (found == entries_.end()) {
    if (entries_.size() >= spec_.maxEntries) {
      ++dropped_;
      return;
    }
    hw::AccessEntry entry;
    entry.write = write;
    entry.pc = pc_;
    entry.minAddress = entry.maxAddress = address;
    found = entries_.emplace(key, entry).first;
  }
  hw::AccessEntry& entry = found->second;
  ++entry.count;
  entry.minAddress = std::min(entry.minAddress, address);
  entry.maxAddress = std::max(entry.maxAddress, address);
  entry.value = value;
  entry.cycles = cycles;
}

hw::AccessLogOutput AccessLog::output() const {
  hw::AccessLogOutput output;
  output.active = active_;
  output.total = total_;
  output.dropped = dropped_;
  output.entries.reserve(entries_.size());
  for (const auto& item : entries_) output.entries.push_back(item.second);
  std::stable_sort(output.entries.begin(), output.entries.end(), [](const hw::AccessEntry& left, const hw::AccessEntry& right) { return left.count > right.count; });
  return output;
}

}  // namespace ember::logic::machine_debug
