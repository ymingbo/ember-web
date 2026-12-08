/*
 * ------------------------------------------------------------------------
 * 名称：cpm-file-system.hpp
 * 说明：Apple CP/M 磁盘（Z80 SoftCard 的 CP/M 2.2）的文件系统：只读（列目录、导出文件）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-06
 * 备注：磁盘参数是 Apple CP/M 的固定值：块 1024 字节（8 条 128 字节的记录），前 3 道留给系统，
 *       目录占块 0 与块 1（64 项，每项 32 字节），数据块号为 1 字节、从第 3 道起算，没有子目录；
 *       第 n 个 256 字节逻辑扇区在磁盘上的物理扇区是 (3 × n) 除以 16 的余数，每个扇区放两条记录；
 *       一个文件由若干个目录项（范围）组成，每个范围最多 16 个块（128 条记录），
 *       范围号 = 第 12 字节 + 第 14 字节 × 32，第 15 字节是这个范围里的记录数；
 *       文件大小只知道记录数（128 字节的整数倍），没有字节数；
 *       文件名与扩展名各字节的最高位是属性：文件名第 1 字节是只读，第 2 字节是系统文件；
 *       用户号不是 0 的文件，名称前面加“用户号:”；用户号 0x1F 的目录项是系统区的占位（如“cp/m sys”），不列出。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "contracts/filemanager/disk-file-system.hpp"
#include "logic/filemanager/apple-image.hpp"

namespace ember::logic::filemanager {

/** Apple CP/M 文件系统（只读）。 */
class CpmFileSystem final : public contracts::filemanager::DiskFileSystem {
 public:
  /**
   * 打开识别为 Apple CP/M 的镜像。
   * @param image 镜像字节，只读；必须活得比返回的对象久。
   * @param identity 识别结果（扇区顺序与道数）。
   */
  [[nodiscard]] static std::unique_ptr<CpmFileSystem> open(std::vector<std::uint8_t>& image, const AppleIdentity& identity);

  [[nodiscard]] const contracts::filemanager::FileSystemTraits& traits() const override { return traits_; }
  [[nodiscard]] contracts::filemanager::FileSystemSpace space() override;
  [[nodiscard]] std::vector<contracts::filemanager::DiskEntry> list(const contracts::filemanager::EntryPath& directory) override;
  void rename(const contracts::filemanager::EntryPath& entry, const std::string& name) override;
  void remove(const contracts::filemanager::EntryPath& entry) override;
  void move(const contracts::filemanager::EntryPath& entry, const contracts::filemanager::EntryPath& targetDirectory) override;
  void makeDirectory(const contracts::filemanager::EntryPath& directory, const std::string& name) override;
  [[nodiscard]] contracts::filemanager::ExportedFile readFile(const contracts::filemanager::EntryPath& entry) override;
  std::string writeFile(const contracts::filemanager::EntryPath& directory, const std::string& windowsName, std::span<const std::uint8_t> content) override;

 private:
  /** 目录里的一个范围（一个有效的目录项）。 */
  struct Extent {
    std::uint32_t index{0};
    std::uint32_t records{0};
    std::vector<std::uint32_t> blocks;
  };

  /** 一个文件：同一个用户号、文件名、扩展名的全部范围。 */
  struct File {
    std::string name;
    std::string type;
    unsigned user{0};
    bool readOnly{false};
    std::vector<Extent> extents;

    /** 界面显示的名称。 */
    [[nodiscard]] std::string displayName() const;
    /** 文件的记录数。 */
    [[nodiscard]] std::uint64_t recordCount() const;
  };

  CpmFileSystem(std::vector<std::uint8_t>& image, const AppleIdentity& identity);

  /** 第 track 道的第 record 条记录（128 字节）。 */
  [[nodiscard]] const std::uint8_t* recordAt(unsigned track, unsigned record) const;
  /** 数据块里的第 index 条记录。 */
  [[nodiscard]] const std::uint8_t* blockRecord(std::uint32_t block, unsigned index) const;
  /** 读出目录里的全部文件，按第一个范围在磁盘上出现的顺序；目录项不合法时抛 filemanager.corrupt。 */
  [[nodiscard]] std::vector<File> readFiles() const;
  [[nodiscard]] const File& findFile(const std::vector<File>& files, const contracts::filemanager::EntryPath& path) const;

  std::vector<std::uint8_t> linear_;
  /** 磁盘上的块总数（含目录占用的两块）。 */
  std::uint32_t totalBlocks_{0};
  contracts::filemanager::FileSystemTraits traits_;
};

}  // namespace ember::logic::filemanager
