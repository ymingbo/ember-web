/*
 * ------------------------------------------------------------------------
 * 名称：cpm-file-system.cpp
 * 说明：Apple CP/M 文件系统（只读）的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-06
 * 备注：无。
 * ------------------------------------------------------------------------
 */

#include "logic/filemanager/cpm-file-system.hpp"

#include <algorithm>
#include <cstring>

#include "contracts/filemanager/filemanager-error.hpp"
#include "logic/filemanager/disk-text.hpp"
#include "shared/disk/apple-sector-order.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::logic::filemanager {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::filemanager;

namespace {

constexpr unsigned RESERVED_TRACKS = 3;
constexpr std::size_t RECORD_SIZE = 128;
constexpr unsigned RECORDS_PER_TRACK = 32;
constexpr unsigned RECORDS_PER_BLOCK = 8;
constexpr std::size_t BLOCK_SIZE = RECORDS_PER_BLOCK * RECORD_SIZE;
constexpr unsigned BLOCKS_PER_TRACK = RECORDS_PER_TRACK / RECORDS_PER_BLOCK;
/** 目录占块 0 与块 1，共 16 条记录、64 个目录项。 */
constexpr unsigned DIRECTORY_BLOCKS = 2;
constexpr std::size_t ENTRY_SIZE = 32;
constexpr unsigned BLOCKS_PER_EXTENT = 16;
constexpr std::uint32_t RECORDS_PER_EXTENT = 128;
constexpr std::uint8_t FREE_ENTRY = 0xE5;
constexpr unsigned MAX_USER = 15;
/** 用户号 0x1F 的目录项是系统区的占位（如“cp/m sys”、“DOS 3.3”），不是文件。 */
constexpr std::uint8_t RESERVED_USER = 0x1F;
/** 逻辑扇区到物理扇区的交错步长。 */
constexpr unsigned SECTOR_SKEW = 3;

[[noreturn]] void fail(std::string_view code, const std::string& message) { throw shared::CoreError(code, message); }

[[noreturn]] void failReadOnly() { fail(api::ERROR_READ_ONLY, tr("Apple CP/M 的镜像目前只能查看，不能修改")); }

/** 一段文字去掉末尾的空格。 */
std::string trimRight(std::string text) {
  while (!text.empty() && text.back() == ' ') text.pop_back();
  return text;
}

/** 目录项里的一段名称（去掉属性位、末尾空格）。 */
std::string nameField(const std::uint8_t* bytes, std::size_t length) {
  std::string text;
  for (std::size_t i = 0; i < length; ++i) text.push_back(static_cast<char>(bytes[i] & 0x7F));
  return trimRight(std::move(text));
}

}  // namespace

std::string CpmFileSystem::File::displayName() const {
  std::string text = type.empty() ? name : name + "." + type;
  if (user != 0) text = std::to_string(user) + ":" + text;
  return text;
}

std::uint64_t CpmFileSystem::File::recordCount() const {
  std::uint64_t count = 0;
  for (const Extent& extent : extents) count = std::max<std::uint64_t>(count, static_cast<std::uint64_t>(extent.index) * RECORDS_PER_EXTENT + extent.records);
  return count;
}

std::unique_ptr<CpmFileSystem> CpmFileSystem::open(std::vector<std::uint8_t>& image, const AppleIdentity& identity) {
  return std::unique_ptr<CpmFileSystem>(new CpmFileSystem(image, identity));
}

CpmFileSystem::CpmFileSystem(std::vector<std::uint8_t>& image, const AppleIdentity& identity)
    : linear_(appleToLinear(image, identity.fileOrder, AppleOrder::Dos, identity.tracks, APPLE_SECTORS, identity.dataOffset)),
      totalBlocks_((identity.tracks - RESERVED_TRACKS) * BLOCKS_PER_TRACK) {
  traits_.formatId = "cpm";
  traits_.formatName = "Apple CP/M";
  traits_.writable = false;
  traits_.subdirectories = false;
}

const std::uint8_t* CpmFileSystem::recordAt(unsigned track, unsigned record) const {
  const unsigned physical = ((record >> 1) * SECTOR_SKEW) % APPLE_SECTORS;
  const unsigned dosSector = shared::APPLE_DOS_INVERSE[physical];
  return linear_.data() + (static_cast<std::size_t>(track) * APPLE_SECTORS + dosSector) * APPLE_SECTOR_SIZE + (record & 1U) * RECORD_SIZE;
}

const std::uint8_t* CpmFileSystem::blockRecord(std::uint32_t block, unsigned index) const {
  if (block >= totalBlocks_) fail(api::ERROR_CORRUPT, tr("磁盘的块号超出范围，文件系统已损坏"));
  return recordAt(RESERVED_TRACKS + block / BLOCKS_PER_TRACK, (block % BLOCKS_PER_TRACK) * RECORDS_PER_BLOCK + index);
}

std::vector<CpmFileSystem::File> CpmFileSystem::readFiles() const {
  std::vector<File> files;
  for (unsigned block = 0; block < DIRECTORY_BLOCKS; ++block) {
    for (unsigned index = 0; index < RECORDS_PER_BLOCK; ++index) {
      const std::uint8_t* record = blockRecord(block, index);
      for (std::size_t offset = 0; offset < RECORD_SIZE; offset += ENTRY_SIZE) {
        const std::uint8_t* entry = record + offset;
        if (entry[0] == FREE_ENTRY || entry[0] == RESERVED_USER) continue;
        const unsigned extentNumber = entry[12];
        const unsigned module = entry[14] & 0x3FU;
        const unsigned records = entry[15];
        if (entry[0] > MAX_USER || extentNumber > 31 || records > RECORDS_PER_EXTENT) fail(api::ERROR_CORRUPT, tr("磁盘的目录项不合法，文件系统已损坏"));
        Extent extent;
        extent.index = module * 32 + extentNumber;
        extent.records = records;
        for (unsigned i = 0; i < BLOCKS_PER_EXTENT; ++i) {
          const std::uint8_t pointer = entry[16 + i];
          if (pointer >= totalBlocks_ && pointer != 0) fail(api::ERROR_CORRUPT, tr("磁盘的块号超出范围，文件系统已损坏"));
          extent.blocks.push_back(pointer);
        }
        const std::string name = nameField(entry + 1, 8);
        const std::string type = nameField(entry + 9, 3);
        const auto same = [&](const File& file) { return file.user == entry[0] && file.name == name && file.type == type; };
        auto found = std::find_if(files.begin(), files.end(), same);
        if (found == files.end()) {
          File file;
          file.user = entry[0];
          file.name = name;
          file.type = type;
          file.readOnly = (entry[1] & 0x80U) != 0;
          files.push_back(std::move(file));
          found = files.end() - 1;
        }
        found->extents.push_back(std::move(extent));
      }
    }
  }
  for (File& file : files) {
    std::sort(file.extents.begin(), file.extents.end(), [](const Extent& a, const Extent& b) { return a.index < b.index; });
  }
  return files;
}

const CpmFileSystem::File& CpmFileSystem::findFile(const std::vector<File>& files, const api::EntryPath& path) const {
  if (path.size() != 1) fail(api::ERROR_ENTRY_NOT_FOUND, trf("找不到 {back}", {{"back", (path.empty() ? std::string(tr("条目")) : path.back())}}));
  for (const File& file : files) {
    if (equalsIgnoreCase(file.displayName(), path.front())) return file;
  }
  fail(api::ERROR_ENTRY_NOT_FOUND, trf("找不到 {front}", {{"front", path.front()}}));
}

api::FileSystemSpace CpmFileSystem::space() {
  std::vector<char> used(totalBlocks_, 0);
  for (unsigned block = 0; block < DIRECTORY_BLOCKS && block < totalBlocks_; ++block) used[block] = 1;
  for (const File& file : readFiles()) {
    for (const Extent& extent : file.extents) {
      for (const std::uint32_t block : extent.blocks) {
        if (block != 0) used[block] = 1;
      }
    }
  }
  std::uint64_t freeBlocks = 0;
  for (std::uint32_t block = DIRECTORY_BLOCKS; block < totalBlocks_; ++block) {
    if (used[block] == 0) ++freeBlocks;
  }
  const std::uint64_t capacityBlocks = totalBlocks_ > DIRECTORY_BLOCKS ? totalBlocks_ - DIRECTORY_BLOCKS : 0;
  return api::FileSystemSpace{capacityBlocks * BLOCK_SIZE, freeBlocks * BLOCK_SIZE};
}

std::vector<api::DiskEntry> CpmFileSystem::list(const api::EntryPath& directory) {
  if (!directory.empty()) fail(api::ERROR_ENTRY_NOT_FOUND, tr("Apple CP/M 磁盘没有文件夹"));
  std::vector<api::DiskEntry> result;
  for (const File& file : readFiles()) {
    api::DiskEntry item;
    item.name = file.displayName();
    item.type = file.type;
    item.size = static_cast<std::int64_t>(file.recordCount() * RECORD_SIZE);
    item.locked = file.readOnly;
    result.push_back(std::move(item));
  }
  return result;
}

void CpmFileSystem::rename(const api::EntryPath&, const std::string&) { failReadOnly(); }

void CpmFileSystem::remove(const api::EntryPath&) { failReadOnly(); }

void CpmFileSystem::move(const api::EntryPath&, const api::EntryPath&) { fail(api::ERROR_UNSUPPORTED, tr("Apple CP/M 磁盘没有文件夹，不能移动文件")); }

void CpmFileSystem::makeDirectory(const api::EntryPath&, const std::string&) { fail(api::ERROR_UNSUPPORTED, tr("Apple CP/M 磁盘不能新建文件夹")); }

api::ExportedFile CpmFileSystem::readFile(const api::EntryPath& entry) {
  const std::vector<File> files = readFiles();
  const File& file = findFile(files, entry);
  // 范围号不连续（随机存取的稀疏文件）时，没有分配的部分补 0
  std::vector<std::uint8_t> content(static_cast<std::size_t>(file.recordCount()) * RECORD_SIZE, 0);
  for (const Extent& extent : file.extents) {
    for (std::uint32_t index = 0; index < extent.records; ++index) {
      const std::uint32_t block = extent.blocks[index / RECORDS_PER_BLOCK];
      if (block == 0) continue;
      const std::uint8_t* record = blockRecord(block, index % RECORDS_PER_BLOCK);
      std::memcpy(content.data() + (static_cast<std::size_t>(extent.index) * RECORDS_PER_EXTENT + index) * RECORD_SIZE, record, RECORD_SIZE);
    }
  }
  api::ExportedFile exported;
  exported.name = windowsSafeName(file.displayName());
  exported.data = std::move(content);
  return exported;
}

std::string CpmFileSystem::writeFile(const api::EntryPath&, const std::string&, std::span<const std::uint8_t>) { failReadOnly(); }

}  // namespace ember::logic::filemanager
