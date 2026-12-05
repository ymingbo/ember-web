/*
 * ------------------------------------------------------------------------
 * 名称：pyramid-file-system-test.cpp
 * 说明：金字塔 DOS 文件系统的测试：格式化出的空白盘能打开、目录为空、可用空间与真机 INIT 一致；
 *       不是金字塔盘的镜像打不开。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：媒体库“新建空白镜像”的金字塔盘直接用 format 的结果，这里核对它与真机 INIT 后的占用一致。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "logic/filemanager/pyramid-file-system.hpp"

namespace {

using ember::logic::filemanager::PyramidFileSystem;

TEST(PyramidFileSystem, FormattedImageOpensWithAnEmptyCatalogAndRealMachineFreeSpace) {
  std::vector<std::uint8_t> image(143360, 0xA5);
  PyramidFileSystem::format(image);
  const auto fileSystem = PyramidFileSystem::open(image);
  ASSERT_NE(fileSystem, nullptr) << "格式化出的盘要能打开";
  EXPECT_TRUE(fileSystem->list({}).empty()) << "空白盘目录为空";
  const auto space = fileSystem->space();
  EXPECT_EQ(space.capacity, 143360U);
  // 真机 INIT 只占用 0 道（引导）与 17 道（目录）整道，其余 38 道共 532 个扇区空闲
  EXPECT_EQ(space.free, 532U * 256U);
  EXPECT_EQ(fileSystem->traits().sectorsPerTrack, 14U);
  EXPECT_FALSE(fileSystem->traits().writable);
}

TEST(PyramidFileSystem, OpenRejectsImagesThatAreNotPyramidDisks) {
  std::vector<std::uint8_t> wrongSize(1024, 0);
  EXPECT_EQ(PyramidFileSystem::open(wrongSize), nullptr);
  std::vector<std::uint8_t> blank(143360, 0);
  EXPECT_EQ(PyramidFileSystem::open(blank), nullptr) << "没有卷目录表的全 0 镜像不是金字塔盘";
}

}  // namespace