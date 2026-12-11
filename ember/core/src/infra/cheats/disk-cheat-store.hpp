/*
 * ------------------------------------------------------------------------
 * 名称：disk-cheat-store.hpp
 * 说明：金手指文件读写的实现：每个游戏一个文件，放在 <根目录>/<机型与卡带标识>.json，
 *       写入时先写临时文件再改名；用户选定的导入导出文件也经这里读写。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#pragma once

#include <filesystem>

#include "contracts/cheats/cheat-store.hpp"

namespace ember::infra::cheats {

/** 磁盘上的金手指文件。 */
class DiskCheatStore final : public contracts::cheats::CheatStore {
 public:
  /**
   * @param root 存放各游戏文件的目录（用户数据目录下的 config/cheats），不存在时第一次保存才创建。
   */
  explicit DiskCheatStore(std::filesystem::path root);

  [[nodiscard]] std::optional<std::string> loadGame(const std::string& identity) override;
  void saveGame(const std::string& identity, const std::string& text) override;
  void eraseGame(const std::string& identity) override;
  [[nodiscard]] std::string readFile(const std::string& path, std::size_t maxBytes) override;
  void writeFile(const std::string& path, const std::string& text) override;

 private:
  [[nodiscard]] std::filesystem::path gamePath(const std::string& identity) const;

  std::filesystem::path root_;
};

}  // namespace ember::infra::cheats
