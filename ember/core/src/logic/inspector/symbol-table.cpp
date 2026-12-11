/*
 * ------------------------------------------------------------------------
 * 名称：symbol-table.cpp
 * 说明：符号表的实现，见 symbol-table.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/symbol-table.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

#include "contracts/inspector/inspector-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::inspector {

namespace api = contracts::inspector;

namespace {

std::string lower(const std::string& text) {
  std::string result = text;
  std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return result;
}

bool before(const api::SymbolInfo& left, const api::SymbolInfo& right) { return left.address != right.address ? left.address < right.address : left.name.size() < right.name.size(); }

}  // namespace

void SymbolTable::load(std::vector<api::SymbolInfo> symbols, bool replace) {
  const std::size_t total = (replace ? 0 : symbols_.size()) + symbols.size();
  if (total > MAX_SYMBOLS) throw shared::CoreError(api::ERROR_SYMBOL_LIMIT, "符号最多 " + std::to_string(MAX_SYMBOLS) + " 个，合计 " + std::to_string(total) + " 个");
  if (replace) symbols_.clear();
  symbols_.insert(symbols_.end(), std::make_move_iterator(symbols.begin()), std::make_move_iterator(symbols.end()));
  std::stable_sort(symbols_.begin(), symbols_.end(), before);
}

std::vector<api::SymbolInfo> SymbolTable::find(const std::string& query, std::size_t limit, std::size_t& total) const {
  const std::string needle = lower(query);
  std::vector<api::SymbolInfo> found;
  total = 0;
  for (const api::SymbolInfo& symbol : symbols_) {
    if (!needle.empty() && lower(symbol.name).find(needle) == std::string::npos) continue;
    ++total;
    if (found.size() < limit) found.push_back(symbol);
  }
  return found;
}

std::optional<api::SymbolMatch> SymbolTable::resolve(std::uint32_t address, std::uint32_t maxOffset) const {
  // 第一个地址大于 address 的符号的前一个，
  // 才是不大于它的最近的符号（同地址里名字最短的排在最前，要取到这一组的第一个）。
  const auto next = std::upper_bound(symbols_.begin(), symbols_.end(), address, [](std::uint32_t value, const api::SymbolInfo& symbol) { return value < symbol.address; });
  if (next == symbols_.begin()) return std::nullopt;
  const std::uint32_t nearest = (next - 1)->address;
  if (address - nearest > maxOffset) return std::nullopt;
  const auto first = std::lower_bound(symbols_.begin(), symbols_.end(), nearest, [](const api::SymbolInfo& symbol, std::uint32_t value) { return symbol.address < value; });
  return api::SymbolMatch{address, first->name, address - nearest};
}

}  // namespace ember::logic::inspector
