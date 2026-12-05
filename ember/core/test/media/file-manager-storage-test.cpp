/*
 * ------------------------------------------------------------------------
 * 名称：file-manager-storage-test.cpp
 * 说明：媒体库目录存取的磁盘实现测试：路径校验（拒绝越出目录）、列出、读取、就地改写、
 *       新建、重命名、移动、复制、删除、新建文件夹。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：用临时目录里的真实文件；回收站传空（直接删除）。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "infra/filemanager/file-manager-storage.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace fs = std::filesystem;
using ember::infra::filemanager::FileManagerStorageOnDisk;

struct TempRoot {
  fs::path path;
  FileManagerStorageOnDisk storage;
  TempRoot() : storage(nullptr) {
    path = fs::temp_directory_path() / ("ember-fm-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(path);
    // 一个软盘镜像与一个子文件夹
    std::ofstream(path / "a.dsk", std::ios::binary).write("XYZW", 4);
    fs::create_directories(path / "sub");
    std::ofstream(path / "sub" / "b.nes", std::ios::binary).put('Y');
  }
  ~TempRoot() {
    std::error_code error;
    fs::remove_all(path, error);
  }
  std::string root() const {
    const auto u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
  }
};

TEST(FileManagerStorage, RejectsPathsThatEscapeTheRoot) {
  TempRoot t;
  bool available = false;
  EXPECT_THROW(static_cast<void>(t.storage.list(t.root(), "../", available)), ember::shared::CoreError);
  EXPECT_THROW(static_cast<void>(t.storage.list(t.root(), "sub/../../", available)), ember::shared::CoreError);
  EXPECT_THROW(static_cast<void>(t.storage.read(t.root(), "../a.dsk")), ember::shared::CoreError);
  EXPECT_THROW(static_cast<void>(t.storage.read(t.root(), "C:/a.dsk")), ember::shared::CoreError);
  EXPECT_THROW(static_cast<void>(t.storage.read(t.root(), "sub\\b.nes")), ember::shared::CoreError);
  EXPECT_THROW(static_cast<void>(t.storage.read(t.root(), "")), ember::shared::CoreError);
}

TEST(FileManagerStorage, ListsFoldersAndFilesWithoutRecursing) {
  TempRoot t;
  bool available = false;
  const auto entries = t.storage.list(t.root(), "", available);
  EXPECT_TRUE(available);
  // 直接内容：a.dsk 与 sub，不递归进 sub
  bool hasA = false;
  bool hasSub = false;
  for (const auto& entry : entries) {
    if (entry.path == "a.dsk") hasA = true;
    if (entry.path == "sub" && entry.directory) hasSub = true;
    EXPECT_NE(entry.path, "sub/b.nes") << "不递归";
  }
  EXPECT_TRUE(hasA);
  EXPECT_TRUE(hasSub);
  const auto sub = t.storage.list(t.root(), "sub", available);
  ASSERT_EQ(sub.size(), 1U);
  EXPECT_EQ(sub[0].path, "sub/b.nes");
}

TEST(FileManagerStorage, ReadsAndWritesImageBytesInPlace) {
  TempRoot t;
  const auto bytes = t.storage.read(t.root(), "a.dsk");
  ASSERT_EQ(bytes.size(), 4U);
  EXPECT_EQ(bytes[0], 'X');
  const std::vector<std::uint8_t> patch{'A', 'B'};
  t.storage.writeAt(t.root(), "a.dsk", 0, patch);
  const auto updated = t.storage.read(t.root(), "a.dsk");
  ASSERT_EQ(updated.size(), 4U);
  EXPECT_EQ(updated[0], 'A');
  EXPECT_EQ(updated[1], 'B');
  EXPECT_EQ(updated[2], 'Z') << "只改写入的一段";
}

TEST(FileManagerStorage, CreatesRenamesMovesCopiesAndRemoves) {
  TempRoot t;
  const std::vector<std::uint8_t> content{1, 2, 3};
  const std::string created = t.storage.create(t.root(), "", "new", "dsk", content);
  EXPECT_EQ(created, "new.dsk");
  EXPECT_TRUE(fs::exists(t.path / "new.dsk"));
  // 重名自动加后缀
  const std::string second = t.storage.create(t.root(), "", "new", "dsk", content);
  EXPECT_NE(second, created);
  // 重命名
  const std::string renamed = t.storage.renameItem(t.root(), "new.dsk", "renamed.dsk");
  EXPECT_EQ(renamed, "renamed.dsk");
  EXPECT_FALSE(fs::exists(t.path / "new.dsk"));
  // 移动到 sub
  const auto moved = t.storage.moveItems(t.root(), {"renamed.dsk"}, "sub");
  ASSERT_EQ(moved.size(), 1U);
  EXPECT_TRUE(fs::exists(t.path / "sub" / "renamed.dsk"));
  // 复制回根
  const auto copied = t.storage.copyItems(t.root(), {"sub/renamed.dsk"}, "");
  ASSERT_EQ(copied.size(), 1U);
  EXPECT_TRUE(fs::exists(t.path / "renamed.dsk"));
  // 删除（回收站为空，直接删）
  t.storage.removeItems(t.root(), {"renamed.dsk"});
  EXPECT_FALSE(fs::exists(t.path / "renamed.dsk"));
}

TEST(FileManagerStorage, MakesFoldersWithUniqueNames) {
  TempRoot t;
  const std::string first = t.storage.makeFolder(t.root(), "", "folder");
  EXPECT_TRUE(fs::is_directory(t.path / first));
  const std::string second = t.storage.makeFolder(t.root(), "", "folder");
  EXPECT_NE(second, first);
  EXPECT_TRUE(fs::is_directory(t.path / second));
}

TEST(FileManagerStorage, StatAndMissingImage) {
  TempRoot t;
  const auto info = t.storage.stat(t.root(), "a.dsk");
  ASSERT_TRUE(info.has_value());
  EXPECT_EQ(info->size, 4U);
  EXPECT_FALSE(t.storage.stat(t.root(), "nope.dsk").has_value());
  EXPECT_THROW(static_cast<void>(t.storage.read(t.root(), "nope.dsk")), ember::shared::CoreError);
}

}  // namespace