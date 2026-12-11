/*
 * ------------------------------------------------------------------------
 * 名称：tile-service.hpp
 * 说明：inspector 契约：图块服务：把内存里的图块画成 PNG，把 PNG 转回图块写进内存。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：用来看和改 NES 的 CHR、各机型的字库字模；写入 ROM 空间时经 ROM 改写服务，只改内存里的副本。
 *       错误码见 inspector-error.hpp。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ember::contracts::inspector {

/** 图块格式与调色板的参数，导出与导入共用。 */
struct TileFormatSpec {
  /** 排列：1bpp（每像素 1 位）、2bpp（NES 平面）、gb2bpp（GB 交错）。 */
  std::string format{"2bpp"};
  /** 图块的宽高；2 位格式固定 8，1 位格式 8 或 16。 */
  unsigned tileWidth{8};
  unsigned tileHeight{8};
  /** 1 位格式的位序：true 表示最低位在最左边。 */
  bool lsbFirst{false};
  /** 四种颜色（RRGGBB 十六进制）；为空时用四级灰度。 */
  std::vector<std::string> palette;
  /** 整数放大倍数。 */
  unsigned scale{1};
};

/** 导出图块的参数。 */
struct TileExportOptions {
  TileFormatSpec spec;
  /** 内存空间。 */
  std::string space;
  /** 起始地址。 */
  std::uint32_t address{0};
  /** 字节数；0 表示到空间末尾。 */
  std::uint32_t length{0};
  /** 每行几个图块。 */
  unsigned columns{16};
  /** 给出时把 PNG 存到调试输出目录下的这个文件。 */
  std::string file;
};

/** 导出图块的结果。 */
struct TileExportReport {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::uint64_t tiles{0};
  /** 实际读的字节数。 */
  std::uint32_t length{0};
  std::vector<std::uint8_t> png;
  /** 保存后的完整路径；没有保存时为空。 */
  std::string file;
};

/** 导入图块的参数。 */
struct TileImportOptions {
  TileFormatSpec spec;
  /** 写进的内存空间。 */
  std::string space;
  /** 起始地址。 */
  std::uint32_t address{0};
  /** 调试输出目录下的 PNG 文件。 */
  std::string file;
};

/** 导入图块的结果。 */
struct TileImportReport {
  std::uint64_t tiles{0};
  std::uint64_t written{0};
  /** 是否经 ROM 改写（空间是卡带的 ROM）。 */
  bool rom{false};
};

/** 图块服务。 */
class TileService {
 public:
  virtual ~TileService() = default;

  /**
   * 把内存里的图块画成 PNG。
   * @throws shared::CoreError inspector.unknownSpace、
   *   inspector.outOfRange、inspector.invalidTiles 等。
   */
  virtual TileExportReport exportTiles(const TileExportOptions& options) = 0;

  /**
   * 把 PNG 转成图块字节写进内存。
   * @throws shared::CoreError inspector.invalidTiles、
   *   inspector.readOnly、inspector.fileNotFound 等。
   */
  virtual TileImportReport importTiles(const TileImportOptions& options) = 0;
};

}  // namespace ember::contracts::inspector
