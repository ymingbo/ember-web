/*
 * ------------------------------------------------------------------------
 * 名称：state-files.hpp
 * 说明：states 契约：存档文件的读写：槽文件的路径、原子写入与读取。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：路径是 UTF-8 文字；写入先写临时文件再改名；读取时文件不存在返回空。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ember::contracts::states {

/** 存档文件的读写；可在任意线程调用。 */
class StateFiles {
 public:
  virtual ~StateFiles() = default;

  /** 一个存档槽的文件路径（identity 是机型与卡带的标识，会换成安全的目录名）。 */
  [[nodiscard]] virtual std::string slotPath(const std::string& identity, int slot) const = 0;

  /**
   * 写文件：先建目录，再写临时文件后改名。
   * @throws shared::CoreError states.fileFailed。
   */
  virtual void write(const std::string& path, std::span<const std::uint8_t> bytes) = 0;

  /**
   * 读文件；不存在时返回空。
   * @param maxBytes 允许的最大字节数，更大时抛出 states.fileFailed。
   * @throws shared::CoreError states.fileFailed。
   */
  [[nodiscard]] virtual std::optional<std::vector<std::uint8_t>> read(const std::string& path, std::size_t maxBytes) = 0;
};

}  // namespace ember::contracts::states
