/*
 * ------------------------------------------------------------------------
 * 名称：disk-state-files.hpp
 * 说明：存档文件读写的实现：槽文件放在 <用户数据目录>/states/<机型与卡带标识>/slot-N.es，
 *       写入时先写临时文件再改名。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#pragma once

#include <filesystem>

#include "contracts/states/state-files.hpp"

namespace ember::infra::states {

/** 磁盘上的存档文件。 */
class DiskStateFiles final : public contracts::states::StateFiles {
 public:
  /** @param root 用户数据目录。 */
  explicit DiskStateFiles(std::filesystem::path root);

  [[nodiscard]] std::string slotPath(const std::string& identity, int slot) const override;
  void write(const std::string& path, std::span<const std::uint8_t> bytes) override;
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> read(const std::string& path, std::size_t maxBytes) override;

 private:
  std::filesystem::path root_;
};

}  // namespace ember::infra::states
