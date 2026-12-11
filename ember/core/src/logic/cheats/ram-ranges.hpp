/*
 * ------------------------------------------------------------------------
 * 名称：ram-ranges.hpp
 * 说明：从地址映射里取出 RAM 的地址段：镜像地址（同一块存储的另一个地址）只留第一个。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：金手指的内存搜索只搜这些地址，避免同一个值在镜像里出现好几次。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <vector>

#include "contracts/inspector/inspector-service.hpp"
#include "shared/memory-search/memory-search.hpp"

namespace ember::logic::cheats {

/**
 * 地址映射里种类是 ram 的部分，按地址升序；同一个存储区里同一个偏移只出现一次（后出现的镜像去掉）。
 * @param entries 地址映射，按地址升序。
 */
[[nodiscard]] std::vector<shared::search::AddressRange> uniqueRamRanges(const std::vector<contracts::inspector::MemoryMapEntry>& entries);

}  // namespace ember::logic::cheats
