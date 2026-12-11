/*
 * ------------------------------------------------------------------------
 * 名称：symbol-table.hpp
 * 说明：符号表：地址与名字的对照，供反汇编与研究时把地址显示成名字。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：纯数据，不加锁（调用方负责）；同一个地址可以有多个名字，
 *       同一个名字也可以出现多次（如不同的局部标号）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "contracts/inspector/inspector-service.hpp"

namespace ember::logic::inspector {

/** 符号表。 */
class SymbolTable {
 public:
  /** 符号个数上限。 */
  static constexpr std::size_t MAX_SYMBOLS = 200000;

  /**
   * 换掉或追加符号。
   * @throws shared::CoreError inspector.symbolLimit：合计超过 MAX_SYMBOLS。
   */
  void load(std::vector<contracts::inspector::SymbolInfo> symbols, bool replace);

  void clear() { symbols_.clear(); }

  [[nodiscard]] std::size_t size() const { return symbols_.size(); }

  /**
   * 按名字查找（不分大小写，名字里含 query；query 为空时取全部），按地址升序。
   * @param total 返回符合的总个数。
   */
  [[nodiscard]] std::vector<contracts::inspector::SymbolInfo> find(const std::string& query, std::size_t limit, std::size_t& total) const;

  /**
   * 解析一个地址：取地址不大于它、且最近的符号，距离不超过 maxOffset；没有时为空。
   * 同一个地址有多个名字时取名字最短的。
   */
  [[nodiscard]] std::optional<contracts::inspector::SymbolMatch> resolve(std::uint32_t address, std::uint32_t maxOffset) const;

 private:
  /** 按地址升序（同地址按名字长度升序）。 */
  std::vector<contracts::inspector::SymbolInfo> symbols_;
};

}  // namespace ember::logic::inspector
