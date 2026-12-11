/*
 * ------------------------------------------------------------------------
 * 名称：cheat-store.hpp
 * 说明：cheats 契约：金手指文件的读写：每个游戏一个文件，以及用户选定的导入导出文件。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：内容是 UTF-8 文本，格式由 CheatCodec 决定；写入先写临时文件再改名；
 *       游戏文件不存在时 loadGame 返回空；路径是 UTF-8 文字。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>

namespace ember::contracts::cheats {

/** 金手指文件的读写；可在任意线程调用。 */
class CheatStore {
 public:
  virtual ~CheatStore() = default;

  /**
   * 读一个游戏的金手指文件（identity 是机型与卡带的标识，会换成安全的文件名）；文件不存在时返回空。
   * @throws shared::CoreError cheats.fileFailed。
   */
  [[nodiscard]] virtual std::optional<std::string> loadGame(const std::string& identity) = 0;

  /** 保存一个游戏的金手指文件。@throws shared::CoreError cheats.fileFailed。 */
  virtual void saveGame(const std::string& identity, const std::string& text) = 0;

  /**
   * 删除一个游戏的金手指文件；文件不存在时什么也不做。@throws shared::CoreError cheats.fileFailed。
   */
  virtual void eraseGame(const std::string& identity) = 0;

  /**
   * 读用户选定的文件。
   * @param maxBytes 允许的最大字节数，更大时抛出 cheats.fileFailed。
   * @throws shared::CoreError cheats.fileFailed。
   */
  [[nodiscard]] virtual std::string readFile(const std::string& path, std::size_t maxBytes) = 0;

  /** 写用户选定的文件。@throws shared::CoreError cheats.fileFailed。 */
  virtual void writeFile(const std::string& path, const std::string& text) = 0;
};

}  // namespace ember::contracts::cheats
