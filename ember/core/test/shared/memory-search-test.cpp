/*
 * ------------------------------------------------------------------------
 * 名称：memory-search-test.cpp
 * 说明：内存搜索（shared）的测试：快照筛选、比较方式、
 *       多字节数值、只留落在地址段里的候选、参数检查。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：不需要主机与核心。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "shared/memory-search/memory-search.hpp"

namespace {

using ember::shared::search::AddressRange;
using ember::shared::search::MemorySearch;
using ember::shared::search::SearchCompare;
using ember::shared::search::SearchError;
using ember::shared::search::SearchOptions;

SearchOptions byteOptions(std::uint32_t address, std::uint32_t length) {
  SearchOptions options;
  options.space = "cpu";
  options.address = address;
  options.length = length;
  return options;
}

/** 候选地址的列表。 */
std::vector<std::uint32_t> addressesOf(const MemorySearch& search) {
  std::vector<std::uint32_t> result;
  for (const auto& hit : search.list(0, 100)) result.push_back(hit.address);
  return result;
}

TEST(MemorySearch, EveryAddressInTheRangeIsACandidateAtFirst) {
  const MemorySearch search(1, byteOptions(0x10, 4), {1, 2, 3, 4});
  EXPECT_EQ(search.status().count, 4u);
  EXPECT_EQ(addressesOf(search), (std::vector<std::uint32_t>{0x10, 0x11, 0x12, 0x13}));
}

TEST(MemorySearch, EqualKeepsOnlyTheAddressesHoldingTheValueAndLaterFiltersNarrowFurther) {
  MemorySearch search(1, byteOptions(0, 4), {5, 7, 5, 9});
  search.filter(SearchCompare::Equal, 5, {5, 7, 5, 9});
  EXPECT_EQ(addressesOf(search), (std::vector<std::uint32_t>{0, 2}));
  search.filter(SearchCompare::Increased, std::nullopt, {6, 7, 5, 9});
  EXPECT_EQ(addressesOf(search), (std::vector<std::uint32_t>{0}));
  const auto hits = search.list(0, 10);
  ASSERT_EQ(hits.size(), 1u);
  EXPECT_EQ(hits[0].value, 6);
  EXPECT_EQ(hits[0].previous, 5);
}

TEST(MemorySearch, ChangedUnchangedAndExactStepsCompareWithThePreviousSnapshot) {
  MemorySearch search(1, byteOptions(0, 3), {10, 20, 30});
  search.filter(SearchCompare::Any, std::nullopt, {11, 20, 28});
  search.filter(SearchCompare::Changed, std::nullopt, {12, 20, 28});
  EXPECT_EQ(addressesOf(search), (std::vector<std::uint32_t>{0}));

  MemorySearch exact(2, byteOptions(0, 3), {10, 20, 30});
  exact.filter(SearchCompare::Decreased, 2, {10, 18, 29});
  EXPECT_EQ(addressesOf(exact), (std::vector<std::uint32_t>{1}));
}

TEST(MemorySearch, MultiByteValuesFollowTheWidthSignAndByteOrder) {
  SearchOptions options = byteOptions(0, 4);
  options.width = 2;
  MemorySearch little(1, options, {0x34, 0x12, 0xFF, 0xFF});
  little.filter(SearchCompare::Equal, 0x1234, {0x34, 0x12, 0xFF, 0xFF});
  EXPECT_EQ(addressesOf(little), (std::vector<std::uint32_t>{0}));

  options.bigEndian = true;
  MemorySearch big(2, options, {0x12, 0x34, 0xFF, 0xFF});
  big.filter(SearchCompare::Equal, 0x1234, {0x12, 0x34, 0xFF, 0xFF});
  EXPECT_EQ(addressesOf(big), (std::vector<std::uint32_t>{0}));

  options.bigEndian = false;
  options.isSigned = true;
  MemorySearch negative(3, options, {0xFF, 0xFF, 0x00, 0x00});
  negative.filter(SearchCompare::Equal, -1, {0xFF, 0xFF, 0x00, 0x00});
  EXPECT_EQ(addressesOf(negative), (std::vector<std::uint32_t>{0}));
}

TEST(MemorySearch, AListCanSkipAndLimit) {
  const MemorySearch search(1, byteOptions(0, 5), {0, 0, 0, 0, 0});
  const auto hits = search.list(1, 2);
  ASSERT_EQ(hits.size(), 2u);
  EXPECT_EQ(hits[0].address, 1u);
  EXPECT_EQ(hits[1].address, 2u);
}

TEST(MemorySearch, RestrictToKeepsOnlyCandidatesWhollyInsideTheRanges) {
  SearchOptions options = byteOptions(0x100, 8);
  options.width = 2;
  MemorySearch search(1, options, {0, 0, 0, 0, 0, 0, 0, 0});
  search.restrictTo({AddressRange{0x101, 0x103}, AddressRange{0x106, 0x107}});
  // 两字节的数值：0x101 与 0x102 整个落在第一段里，0x106 整个落在第二段里。
  EXPECT_EQ(addressesOf(search), (std::vector<std::uint32_t>{0x101, 0x102, 0x106}));
  EXPECT_EQ(search.status().count, 3u);
  // 之后的筛选只在这些候选里做。
  search.filter(SearchCompare::Any, std::nullopt, {0, 0, 0, 0, 0, 0, 0, 0});
  EXPECT_EQ(search.status().count, 3u);
}

TEST(MemorySearch, BadParametersAreRejectedWithASearchError) {
  SearchOptions wide = byteOptions(0, 4);
  wide.width = 3;
  EXPECT_THROW(MemorySearch(1, wide, {0, 0, 0, 0}), SearchError);

  MemorySearch search(1, byteOptions(0, 2), {1, 2});
  EXPECT_THROW(search.filter(SearchCompare::Equal, std::nullopt, {1, 2}), SearchError);
  EXPECT_THROW(search.filter(SearchCompare::Changed, 5, {1, 2}), SearchError);
  EXPECT_THROW(search.filter(SearchCompare::Equal, 256, {1, 2}), SearchError);
  EXPECT_THROW(search.filter(SearchCompare::Equal, 1, {1}), SearchError);
  EXPECT_THROW(MemorySearch(2, byteOptions(0, 3), {1, 2}), SearchError);
}

}  // namespace
