/*
 * ------------------------------------------------------------------------
 * 名称：ram-ranges.cpp
 * 说明：RAM 地址段的提取，见 ram-ranges.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/cheats/ram-ranges.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>

namespace ember::logic::cheats {

namespace {

/** 存储区里一段已经出现过的偏移，含起点不含终点。 */
using Span = std::pair<std::uint64_t, std::uint64_t>;

/** 从 [start, end) 里去掉已出现的各段，剩下的按偏移升序返回。 */
std::vector<Span> uncovered(std::uint64_t start, std::uint64_t end, const std::vector<Span>& seen) {
  std::vector<Span> rest;
  std::uint64_t at = start;
  for (const Span& span : seen) {
    if (span.second <= at || span.first >= end) continue;
    if (span.first > at) rest.emplace_back(at, span.first);
    at = std::max(at, span.second);
    if (at >= end) break;
  }
  if (at < end) rest.emplace_back(at, end);
  return rest;
}

}  // namespace

std::vector<shared::search::AddressRange> uniqueRamRanges(const std::vector<contracts::inspector::MemoryMapEntry>& entries) {
  std::vector<shared::search::AddressRange> ranges;
  // 每个存储区已经出现过的偏移，按起点排序。
  std::map<std::string, std::vector<Span>> seen;
  for (const auto& entry : entries) {
    if (entry.kind != "ram" || entry.last < entry.first) continue;
    const std::uint64_t length = static_cast<std::uint64_t>(entry.last) - entry.first + 1;
    const std::uint64_t start = entry.offset;
    std::vector<Span>& covered = seen[entry.region];
    for (const Span& piece : uncovered(start, start + length, covered)) {
      const auto first = static_cast<std::uint32_t>(entry.first + (piece.first - start));
      const auto last = static_cast<std::uint32_t>(entry.first + (piece.second - start) - 1);
      // 与上一段紧挨着时并成一段。
      if (!ranges.empty() && ranges.back().last + 1 == first) {
        ranges.back().last = last;
      } else {
        ranges.push_back({first, last});
      }
    }
    covered.emplace_back(start, start + length);
    std::sort(covered.begin(), covered.end());
  }
  return ranges;
}

}  // namespace ember::logic::cheats
