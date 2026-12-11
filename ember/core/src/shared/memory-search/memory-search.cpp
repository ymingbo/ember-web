/*
 * ------------------------------------------------------------------------
 * 名称：memory-search.cpp
 * 说明：内存搜索的实现，见 memory-search.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "shared/memory-search/memory-search.hpp"

#include <utility>

namespace ember::shared::search {

namespace {

/** 参数不合格；文字是给开发者看的，不翻译。 */
[[noreturn]] void invalid(const std::string& message) { throw SearchError(message); }

/** 数值宽度能表示的最小值与最大值。 */
std::pair<std::int64_t, std::int64_t> limits(unsigned width, bool isSigned) {
  const unsigned bits = width * 8U;
  if (isSigned) return {-(std::int64_t{1} << (bits - 1)), (std::int64_t{1} << (bits - 1)) - 1};
  return {0, (std::int64_t{1} << bits) - 1};
}

/** 一个地址的当前值与上一次的值是否符合条件。 */
bool matches(SearchCompare compare, std::optional<std::int64_t> value, std::int64_t current, std::int64_t previous) {
  switch (compare) {
    case SearchCompare::Any:
      return true;
    case SearchCompare::Equal:
      return current == *value;
    case SearchCompare::NotEqual:
      return current != *value;
    case SearchCompare::Greater:
      return current > *value;
    case SearchCompare::GreaterEqual:
      return current >= *value;
    case SearchCompare::Less:
      return current < *value;
    case SearchCompare::LessEqual:
      return current <= *value;
    case SearchCompare::Changed:
      return current != previous;
    case SearchCompare::Unchanged:
      return current == previous;
    case SearchCompare::Increased:
      return value.has_value() ? current - previous == *value : current > previous;
    case SearchCompare::Decreased:
      return value.has_value() ? previous - current == *value : current < previous;
  }
  return false;
}

}  // namespace

void MemorySearch::validate(const SearchOptions& options) {
  if (options.width != 1 && options.width != 2 && options.width != 4) invalid("数值宽度只能是 1、2 或 4 个字节");  // i18n-ignore
}

bool MemorySearch::needsValue(SearchCompare compare) {
  switch (compare) {
    case SearchCompare::Equal:
    case SearchCompare::NotEqual:
    case SearchCompare::Greater:
    case SearchCompare::GreaterEqual:
    case SearchCompare::Less:
    case SearchCompare::LessEqual:
      return true;
    default:
      return false;
  }
}

bool MemorySearch::comparesWithPrevious(SearchCompare compare) {
  return compare == SearchCompare::Changed || compare == SearchCompare::Unchanged || compare == SearchCompare::Increased || compare == SearchCompare::Decreased;
}

MemorySearch::MemorySearch(std::uint32_t id, SearchOptions options, std::vector<std::uint8_t> snapshot) : id_(id), options_(std::move(options)), latest_(std::move(snapshot)), older_(latest_) {
  validate(options_);
  if (latest_.size() != options_.length) invalid("快照的大小与搜索范围不一致");  // i18n-ignore
  const std::size_t candidates = latest_.size() >= options_.width ? latest_.size() - options_.width + 1 : 0;
  alive_.assign(candidates, 1);
  count_ = candidates;
}

void MemorySearch::restrictTo(const std::vector<AddressRange>& ranges) {
  std::uint64_t kept = 0;
  for (std::size_t offset = 0; offset < alive_.size(); ++offset) {
    if (alive_[offset] == 0) continue;
    const std::uint64_t first = static_cast<std::uint64_t>(options_.address) + offset;
    const std::uint64_t last = first + options_.width - 1;
    bool inside = false;
    for (const AddressRange& range : ranges) {
      if (first >= range.first && last <= range.last) {
        inside = true;
        break;
      }
    }
    if (inside) {
      ++kept;
    } else {
      alive_[offset] = 0;
    }
  }
  count_ = kept;
}

std::int64_t MemorySearch::decode(const std::vector<std::uint8_t>& bytes, std::size_t offset) const {
  std::uint64_t raw = 0;
  for (unsigned index = 0; index < options_.width; ++index) {
    const std::uint8_t byte = bytes[offset + (options_.bigEndian ? index : options_.width - 1 - index)];
    raw = (raw << 8) | byte;
  }
  if (options_.isSigned) {
    const unsigned bits = options_.width * 8U;
    const std::uint64_t sign = std::uint64_t{1} << (bits - 1);
    return static_cast<std::int64_t>((raw ^ sign)) - static_cast<std::int64_t>(sign);
  }
  return static_cast<std::int64_t>(raw);
}

void MemorySearch::filter(SearchCompare compare, std::optional<std::int64_t> value, std::vector<std::uint8_t> current) {
  if (current.size() != latest_.size()) invalid("快照的大小与搜索范围不一致");  // i18n-ignore
  if (needsValue(compare) && !value.has_value()) invalid("这种比较方式要给出 value");  // i18n-ignore
  if (!needsValue(compare) && compare != SearchCompare::Increased && compare != SearchCompare::Decreased && value.has_value()) invalid("这种比较方式不用 value");  // i18n-ignore
  if (value.has_value() && !comparesWithPrevious(compare)) {
    const auto [low, high] = limits(options_.width, options_.isSigned);
    if (*value < low || *value > high) {
      invalid("value 超出 " + std::to_string(options_.width) + " 字节" + (options_.isSigned ? "有符号" : "无符号") + "数能表示的范围 " + std::to_string(low) + " 到 " + std::to_string(high));  // i18n-ignore
    }
  }
  std::uint64_t kept = 0;
  for (std::size_t offset = 0; offset < alive_.size(); ++offset) {
    if (alive_[offset] == 0) continue;
    if (matches(compare, value, decode(current, offset), decode(latest_, offset))) {
      ++kept;
    } else {
      alive_[offset] = 0;
    }
  }
  count_ = kept;
  older_ = std::move(latest_);
  latest_ = std::move(current);
}

SearchProgress MemorySearch::status() const { return {id_, options_, count_}; }

std::vector<SearchHit> MemorySearch::list(std::uint32_t offset, std::uint32_t limit) const {
  std::vector<SearchHit> matchesFound;
  std::uint64_t skipped = 0;
  for (std::size_t index = 0; index < alive_.size() && matchesFound.size() < limit; ++index) {
    if (alive_[index] == 0) continue;
    if (skipped++ < offset) continue;
    matchesFound.push_back({options_.address + static_cast<std::uint32_t>(index), decode(latest_, index), decode(older_, index)});
  }
  return matchesFound;
}

}  // namespace ember::shared::search
