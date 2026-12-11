/*
 * ------------------------------------------------------------------------
 * 名称：rom-service.hpp
 * 说明：inspector 契约：ROM 改写服务：改写卡带 ROM、还原、存成 .nes 文件、生成与应用 IPS/BPS 补丁。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：可在任意线程调用，实际访问由模拟线程完成；改动只在内存里，换卡带后消失；错误码见
 *       inspector-error.hpp。补丁里的偏移按存出的 .nes 文件算（16 字节文件头加 PRG 再加 CHR）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ember::contracts::inspector {

/** 一块 ROM 存储区的改动情况。 */
struct RomStorageReport {
  /** 内存空间标识，如 cart.prg。 */
  std::string space;
  /** 在 NES 文件里对应的部分：prg、chr；不是文件里的内容时为空。 */
  std::string section;
  std::uint64_t size{0};
  /** 与刚载入时相比被改动的字节数。 */
  std::uint64_t changed{0};
};

/** ROM 改写操作的结果。 */
struct RomReport {
  std::vector<RomStorageReport> storages;
  /** 全部 ROM 被改动的字节总数。 */
  std::uint64_t changed{0};
  /** 这次写入或应用的字节数。 */
  std::uint64_t written{0};
  /** 保存的文件的完整路径；没有保存时为空。 */
  std::string file;
  /** 保存的文件的字节数。 */
  std::uint64_t fileSize{0};
};

/** 反汇编的结果。 */
struct RomDisassemblyReport {
  /** 保存的源文件的完整路径。 */
  std::string file;
  std::uint64_t banks{0};
  std::uint64_t codeBytes{0};
  std::uint64_t dataBytes{0};
  std::uint64_t labels{0};
  std::uint64_t lines{0};
};

/** ROM 改写服务。 */
class RomService {
 public:
  virtual ~RomService() = default;

  /** 各块 ROM 的改动情况。 */
  virtual RomReport status() = 0;

  /**
   * 改写一块 ROM：从偏移 address 起写入 bytes。
   * @throws shared::CoreError inspector.unknownSpace、inspector.outOfRange 等。
   */
  virtual RomReport write(const std::string& space, std::uint32_t address, std::span<const std::uint8_t> bytes) = 0;

  /**
   * 把调试输出目录下一个文件的全部内容写进 ROM。
   * @throws shared::CoreError 同 write，另有 inspector.fileNotFound、inspector.fileFailed。
   */
  virtual RomReport writeFile(const std::string& space, std::uint32_t address, const std::string& fileName) = 0;

  /** 还原被改动的 ROM；space 为空时全部还原。 */
  virtual RomReport revert(const std::optional<std::string>& space) = 0;

  /**
   * 把当前卡带存成调试输出目录下的 .nes 文件。
   * @throws shared::CoreError inspector.noRomFile、inspector.unsupported。
   */
  virtual RomReport saveNes(const std::string& fileName) = 0;

  /**
   * 生成补丁文件：刚载入时的卡带与当前卡带的差别。
   * @param format ips 或 bps。
   * @throws shared::CoreError inspector.noRomFile、inspector.invalidPatch。
   */
  virtual RomReport createPatch(const std::string& fileName, const std::string& format) = 0;

  /**
   * 把调试输出目录下的补丁文件应用到当前卡带。
   * @throws shared::CoreError inspector.invalidPatch、inspector.fileNotFound。
   */
  virtual RomReport applyPatch(const std::string& fileName) = 0;

  /**
   * 按代码与数据标记把 PRG 反汇编成汇编源文件存到调试输出目录。
   * @param cdlFile 调试输出目录里的标记文件；为空时用内存里现有的标记。
   * @param org 每个 bank 的起始 CPU 地址。
   * @param bankSize bank 大小；0 表示不大于 32 KiB 的 PRG 不分 bank，更大的按 16 KiB。
   * @param lastBankOrg 最后一个 bank 的起始 CPU 地址；省略时 16 KiB 的 bank 放 $C000，其余同 org。
   * @throws shared::CoreError inspector.noCdl、inspector.invalidCdl、inspector.noRomFile。
   */
  virtual RomDisassemblyReport disassemble(const std::string& fileName, const std::string& cdlFile, std::uint32_t org, std::uint32_t bankSize, std::optional<std::uint32_t> lastBankOrg) = 0;
};

}  // namespace ember::contracts::inspector
