/*
 * ------------------------------------------------------------------------
 * 名称：rom-storage.hpp
 * 说明：machines 契约：ROM 文件的存取：读用户选定的源文件，保存各机型的 ROM 版本，列出、读取与选用其中一个。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：ROM 是用户自己的文件，来源路径由主进程根据用户的选择给出；各机型的 ROM 版本保存在用户数据目录的 roms/<机型>/ 下，一个机型可以有多个文件，
 *       当前使用的是其中被选用的一个（选择另外记录，取消选择不删除文件，机型不再支持的旧版本由机型服务经 remove 删除）；扩展卡的 ROM 文件保存在 roms/<机型>/cards/ 下（卡目录），不参与选用；
 *       业务代码按机型标识与文件名引用，不拼接磁盘路径；实现在 infra/machines。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ember::contracts::machines {

/** 已保存的 ROM 的描述。 */
struct StoredRom {
  /** 文件名，不含路径。 */
  std::string fileName;
  /** 文件大小（字节）。 */
  std::int64_t size{0};
};

/** ROM 文件的存取。 */
class RomStorage {
 public:
  virtual ~RomStorage() = default;

  /**
   * 读取用户选定的源文件。
   * @param path 文件路径（UTF-8）。
   * @throws shared::CoreError machines.fileNotFound：文件不存在；machines.fileUnreadable：不是普通文件或读取失败；machines.romInvalid：文件大得不可能是 ROM。
   */
  [[nodiscard]] virtual std::vector<std::uint8_t> readSource(const std::string& path) const = 0;

  /**
   * 列出用户选定的目录及其子目录里可能是 ROM 的文件：扩展名是 .rom（不分大小写）的普通文件，名为 cards 的目录（扩展卡 ROM）整个跳过，按路径排序。
   * @param directory 目录路径（UTF-8）。
   * @return 文件的完整路径（UTF-8）。
   * @throws shared::CoreError machines.fileNotFound：目录不存在；machines.fileUnreadable：不是目录或读取失败。
   */
  [[nodiscard]] virtual std::vector<std::string> listSources(const std::string& directory) const = 0;

  /** 机型当前选用的 ROM；没有选用，或选用的文件已经不在时为空。 */
  [[nodiscard]] virtual std::optional<StoredRom> find(const std::string& machine) const = 0;

  /** 机型的 ROM 目录里的全部 .rom 文件（扩展名不分大小写），按文件名排序；没有时为空。 */
  [[nodiscard]] virtual std::vector<StoredRom> list(const std::string& machine) const = 0;

  /**
   * 读出机型当前选用的 ROM 的内容。
   * @throws shared::CoreError machines.noRom：没有选用；machines.romAccessFailed：读取失败。
   */
  [[nodiscard]] virtual std::vector<std::uint8_t> load(const std::string& machine) const = 0;

  /**
   * 读出机型的 ROM 目录里一个文件的内容。
   * @throws shared::CoreError machines.romFileNotFound：没有这个文件；machines.romAccessFailed：读取失败。
   */
  [[nodiscard]] virtual std::vector<std::uint8_t> loadFile(const std::string& machine, const std::string& fileName) const = 0;

  /**
   * 把文件保存进机型的 ROM 目录，同名的覆盖；不改变选用的文件，也不动目录里的其他文件；新文件先写好再改名，失败时原有的不变。
   * @param machine 机型标识。
   * @param fileName 文件名，不含路径。
   * @param bytes 文件内容。
   * @throws shared::CoreError machines.romAccessFailed。
   */
  virtual void store(const std::string& machine, const std::string& fileName, const std::vector<std::uint8_t>& bytes) = 0;

  /**
   * 选用机型的 ROM 目录里已有的一个文件。
   * @throws shared::CoreError machines.romFileNotFound：没有这个文件；machines.romAccessFailed：记录写不进去。
   */
  virtual void select(const std::string& machine, const std::string& fileName) = 0;

  /**
   * 取消机型的选用，目录里的文件都保留；没有选用时没有效果。
   * @throws shared::CoreError machines.romAccessFailed。
   */
  virtual void clearSelection(const std::string& machine) = 0;

  /**
   * 删除机型的 ROM 目录里的一个文件；文件不在时没有效果；删的是选用的文件时，选用记录一并去掉。
   * @throws shared::CoreError machines.romAccessFailed。
   */
  virtual void remove(const std::string& machine, const std::string& fileName) = 0;

  /** 机型的卡目录里的全部 .rom 文件（扩展名不分大小写），按文件名排序；没有时为空。 */
  [[nodiscard]] virtual std::vector<StoredRom> listCards(const std::string& machine) const = 0;

  /**
   * 读出机型的卡目录里一个文件的内容。
   * @throws shared::CoreError machines.cardFileMissing：没有这个文件；machines.romAccessFailed：读取失败。
   */
  [[nodiscard]] virtual std::vector<std::uint8_t> loadCard(const std::string& machine, const std::string& fileName) const = 0;

  /**
   * 把文件保存进机型的卡目录，同名的直接覆盖；先写好再改名，失败时原有的不变。
   * @throws shared::CoreError machines.romAccessFailed。
   */
  virtual void storeCard(const std::string& machine, const std::string& fileName, const std::vector<std::uint8_t>& bytes) = 0;
};

}  // namespace ember::contracts::machines
