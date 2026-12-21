/*
 * ------------------------------------------------------------------------
 * 名称：disk-rom-storage.hpp
 * 说明：ROM 文件存取的磁盘实现：各机型的 ROM 版本保存在用户数据目录的 roms/<机型>/ 下，一个机型可以有多个文件，当前选用的文件名记在 roms/selection.json。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：保存时先写临时文件再改名，所以失败时原有的文件不变；选择记录读不出或格式不对时当作没有选用任何文件；机型标识由调用方按清单检查过，这里仍拒绝带路径分隔符的名字。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "contracts/machines/rom-storage.hpp"

namespace ember::infra::machines {

/** 磁盘上的 ROM 存取。 */
class DiskRomStorage final : public contracts::machines::RomStorage {
 public:
  /** ROM 源文件的大小上限（字节）。 */
  static constexpr std::uintmax_t MAX_FILE_SIZE = 16ULL * 1024 * 1024;

  /** @param root ROM 根目录（用户数据目录下的 rom）。 */
  explicit DiskRomStorage(std::filesystem::path root) : root_(std::move(root)) {}

  [[nodiscard]] std::vector<std::uint8_t> readSource(const std::string& path) const override;
  [[nodiscard]] std::vector<std::string> listSources(const std::string& directory) const override;
  [[nodiscard]] std::optional<contracts::machines::StoredRom> find(const std::string& machine) const override;
  [[nodiscard]] std::vector<contracts::machines::StoredRom> list(const std::string& machine) const override;
  [[nodiscard]] std::vector<std::uint8_t> load(const std::string& machine) const override;
  [[nodiscard]] std::vector<std::uint8_t> loadFile(const std::string& machine, const std::string& fileName) const override;
  void store(const std::string& machine, const std::string& fileName, const std::vector<std::uint8_t>& bytes) override;
  void select(const std::string& machine, const std::string& fileName) override;
  void clearSelection(const std::string& machine) override;
  void remove(const std::string& machine, const std::string& fileName) override;
  [[nodiscard]] std::vector<contracts::machines::StoredRom> listCards(const std::string& machine) const override;
  [[nodiscard]] std::vector<std::uint8_t> loadCard(const std::string& machine, const std::string& fileName) const override;
  void storeCard(const std::string& machine, const std::string& fileName, const std::vector<std::uint8_t>& bytes) override;

 private:
  /** 机型的目录。 */
  [[nodiscard]] std::filesystem::path directoryOf(const std::string& machine) const;
  /** 机型的卡目录（机型目录下的 cards）。 */
  [[nodiscard]] std::filesystem::path cardDirectoryOf(const std::string& machine) const;
  /** 机型目录里一个文件的路径；文件名只能是普通的名字。 */
  [[nodiscard]] std::filesystem::path fileOf(const std::string& machine, const std::string& fileName) const;
  /** 读出选择记录：机型标识到文件名；读不出或格式不对时为空。 */
  [[nodiscard]] std::map<std::string, std::string> readSelection() const;
  /** 写入选择记录：先写临时文件再改名。 */
  void writeSelection(const std::map<std::string, std::string>& selection) const;

  std::filesystem::path root_;
};

}  // namespace ember::infra::machines
