/*
 * ------------------------------------------------------------------------
 * 名称：memory-search.hpp
 * 说明：内存搜索：对一段内存读一份快照，之后每次重新读一份，
 *       按“等于某个值”“变大了”这类条件逐步筛掉不符合的地址，直到剩下几个。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：纯数据处理，不读主机；快照由调用方读好交进来。
 *       数值可以是 1、2、4 字节，有符号或无符号，高位在前或在后，
 *       每个起始地址都是候选（不要求对齐），也可以只留落在给定地址段里的候选。
 *       每次搜索保存两份快照（最近一次与再上一次），所以范围有上限。
 *       参数不合格时抛出 SearchError，由调用的模块换成自己的错误码。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace ember::shared::search {

/** 内存搜索的比较方式。 */
enum class SearchCompare : std::uint8_t {
  /** 不筛选，只重新读一份当前内容作为下一次比较的“上一次”。 */
  Any,
  /** 等于给定的值。 */
  Equal,
  /** 不等于给定的值。 */
  NotEqual,
  /** 大于给定的值。 */
  Greater,
  /** 大于或等于给定的值。 */
  GreaterEqual,
  /** 小于给定的值。 */
  Less,
  /** 小于或等于给定的值。 */
  LessEqual,
  /** 和上一次相比变了。 */
  Changed,
  /** 和上一次相比没变。 */
  Unchanged,
  /** 和上一次相比变大；给了值时必须正好大这么多。 */
  Increased,
  /** 和上一次相比变小；给了值时必须正好小这么多。 */
  Decreased
};

/** 开始一次内存搜索的范围与数值格式。 */
struct SearchOptions {
  /** 搜索的内存空间。 */
  std::string space;
  /** 搜索范围的起始地址。 */
  std::uint32_t address{0};
  /** 搜索范围的字节数；0 表示从起始地址到空间末尾。 */
  std::uint32_t length{0};
  /** 数值的字节宽度：1、2、4。 */
  unsigned width{1};
  /** 按有符号数比较。 */
  bool isSigned{false};
  /** 多字节数值按高位在前。 */
  bool bigEndian{false};
};

/** 一次内存搜索的状态。 */
struct SearchProgress {
  std::uint32_t id{0};
  SearchOptions options;
  /** 现在还符合条件的地址个数。 */
  std::uint64_t count{0};
};

/** 一个符合条件的地址。 */
struct SearchHit {
  std::uint32_t address{0};
  /** 最近一次读到的值。 */
  std::int64_t value{0};
  /** 再上一次读到的值（刚开始搜索时与 value 相同）。 */
  std::int64_t previous{0};
};

/** 一段连续的地址，含两端。 */
struct AddressRange {
  std::uint32_t first{0};
  std::uint32_t last{0};
};

/** 搜索的参数不合格（数值宽度、快照大小、比较方式与值）。 */
class SearchError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/** 一次内存搜索。 */
class MemorySearch {
 public:
  /** 一次搜索能覆盖的字节数上限。 */
  static constexpr std::uint32_t MAX_LENGTH = 4U * 1024U * 1024U;

  /** 检查数值格式：宽度只能是 1、2、4。@throws SearchError。 */
  static void validate(const SearchOptions& options);

  /** 比较方式是否要求给出值。 */
  [[nodiscard]] static bool needsValue(SearchCompare compare);

  /** 比较方式是否要和上一次的快照比较。 */
  [[nodiscard]] static bool comparesWithPrevious(SearchCompare compare);

  /**
   * 创建搜索：范围内每个起始地址都是候选。
   * @param snapshot 范围内的全部字节（options.length 个）。
   * @throws SearchError 宽度不合格，或快照大小与范围不一致。
   */
  MemorySearch(std::uint32_t id, SearchOptions options, std::vector<std::uint8_t> snapshot);

  /** 只留整个数值都落在某一段里的候选（地址按 options.address 起算的总线地址）。 */
  void restrictTo(const std::vector<AddressRange>& ranges);

  /**
   * 用新的一份快照筛选：不符合条件的地址不再是候选，然后新快照成为“上一次”。
   * @param value 与值比较的方式要给出；Increased、
   *   Decreased 可以给出（必须正好变这么多）；其余不用。
   * @throws SearchError 快照大小不对、缺值、值超出数值宽度能表示的范围。
   */
  void filter(SearchCompare compare, std::optional<std::int64_t> value, std::vector<std::uint8_t> current);

  [[nodiscard]] SearchProgress status() const;

  /** 候选地址（按地址升序，从第 offset 个起最多 limit 个）。 */
  [[nodiscard]] std::vector<SearchHit> list(std::uint32_t offset, std::uint32_t limit) const;

 private:
  /** 从 bytes 里读起始偏移 offset 处的数值。 */
  [[nodiscard]] std::int64_t decode(const std::vector<std::uint8_t>& bytes, std::size_t offset) const;

  std::uint32_t id_;
  SearchOptions options_;
  /** 最近一次的快照，与再上一次的快照。 */
  std::vector<std::uint8_t> latest_;
  std::vector<std::uint8_t> older_;
  /** 每个起始偏移是不是还是候选（1 是）。 */
  std::vector<std::uint8_t> alive_;
  std::uint64_t count_{0};
};

}  // namespace ember::shared::search
