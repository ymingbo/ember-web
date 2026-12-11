/*
 * ------------------------------------------------------------------------
 * 名称：tile-codec.hpp
 * 说明：图块编解码：把图块字节画成图片，把图片转回图块字节；支持 1 位、NES 2 位平面、GB 2 位交错。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：纯算法，不碰文件与内存空间；错误用 inspector.invalidTiles 报告。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ember::logic::inspector {

/** 图块的字节排列。 */
enum class TileKind : std::uint8_t {
  /** 每个像素 1 位，按行排列，每行 tileWidth/8 字节。 */
  OneBit,
  /** NES 的 2 位平面：8×8，先 8 字节低位平面再 8 字节高位平面。 */
  TwoBitPlanar,
  /** GB 的 2 位交错：8×8，每行两个字节（低位在前），共 16 字节。 */
  TwoBitInterleaved
};

/** 图块格式。 */
struct TileFormat {
  TileKind kind{TileKind::TwoBitPlanar};
  /** 图块的宽高；2 位格式固定 8×8，1 位格式可以是 8 或 16。 */
  unsigned tileWidth{8};
  unsigned tileHeight{8};
  /** 1 位格式的位序：true 表示最低位在最左边，默认最高位在最左边。 */
  bool lsbFirst{false};

  /** 每个图块占多少字节。 */
  [[nodiscard]] std::size_t bytesPerTile() const;
  /** 每个像素有几个颜色（2 或 4）。 */
  [[nodiscard]] unsigned colors() const { return kind == TileKind::OneBit ? 2 : 4; }
};

/** 四种颜色（RGB）；1 位格式用第 0 与第 3 种。 */
using TilePalette = std::array<std::array<std::uint8_t, 3>, 4>;

/** 默认的四级灰度调色板。 */
[[nodiscard]] TilePalette defaultTilePalette();

/** 画出的图片：每像素 4 字节 RGBA。 */
struct TileImage {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::uint64_t tiles{0};
  std::vector<std::uint8_t> rgba;
};

/**
 * 把图块字节画成图片：每行 columns 个图块，整数放大 scale 倍；最后不满一个图块的字节补 0。
 * @throws shared::CoreError inspector.invalidTiles（格式不合格，或图片超过 16384×16384）。
 */
[[nodiscard]] TileImage renderTiles(std::span<const std::uint8_t> bytes, const TileFormat& format, unsigned columns, const TilePalette& palette, unsigned scale);

/**
 * 把图片转回图块字节：像素取最接近的调色板颜色；图片宽高必须是图块尺寸乘 scale 的整数倍。
 * @throws shared::CoreError inspector.invalidTiles。
 */
[[nodiscard]] std::vector<std::uint8_t> parseTiles(std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height, const TileFormat& format, const TilePalette& palette, unsigned scale);

}  // namespace ember::logic::inspector
