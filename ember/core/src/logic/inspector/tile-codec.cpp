/*
 * ------------------------------------------------------------------------
 * 名称：tile-codec.cpp
 * 说明：图块编解码的实现，见 tile-codec.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/tile-codec.hpp"

#include <algorithm>
#include <string>

#include "contracts/inspector/inspector-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::inspector {

namespace api = contracts::inspector;

namespace {

/** 图片的边长上限。 */
constexpr std::uint64_t MAX_SIDE = 16384;
constexpr unsigned MAX_SCALE = 16;

[[noreturn]] void invalid(const std::string& message) { throw shared::CoreError(api::ERROR_INVALID_TILES, message); }

void checkFormat(const TileFormat& format) {
  if (format.kind == TileKind::OneBit) {
    if ((format.tileWidth != 8 && format.tileWidth != 16) || (format.tileHeight != 8 && format.tileHeight != 16)) invalid("1 位图块的宽高只能是 8 或 16");
  } else if (format.tileWidth != 8 || format.tileHeight != 8) {
    invalid("2 位图块固定是 8×8");
  }
}

/** 图块里 (x, y) 处的颜色编号。 */
unsigned pixelAt(const std::uint8_t* tile, const TileFormat& format, unsigned x, unsigned y) {
  switch (format.kind) {
    case TileKind::OneBit: {
      const std::uint8_t byte = tile[y * (format.tileWidth / 8) + x / 8];
      const unsigned bit = format.lsbFirst ? x % 8 : 7 - x % 8;
      return (byte >> bit) & 1U;
    }
    case TileKind::TwoBitPlanar: {
      const unsigned bit = 7 - x;
      return ((tile[y] >> bit) & 1U) | (((tile[8 + y] >> bit) & 1U) << 1);
    }
    case TileKind::TwoBitInterleaved: {
      const unsigned bit = 7 - x;
      return ((tile[y * 2] >> bit) & 1U) | (((tile[y * 2 + 1] >> bit) & 1U) << 1);
    }
  }
  return 0;
}

/** 把颜色编号写进图块里 (x, y) 处。 */
void setPixel(std::uint8_t* tile, const TileFormat& format, unsigned x, unsigned y, unsigned value) {
  switch (format.kind) {
    case TileKind::OneBit: {
      const unsigned bit = format.lsbFirst ? x % 8 : 7 - x % 8;
      if (value != 0) tile[y * (format.tileWidth / 8) + x / 8] |= static_cast<std::uint8_t>(1U << bit);
      break;
    }
    case TileKind::TwoBitPlanar:
      if ((value & 1U) != 0) tile[y] |= static_cast<std::uint8_t>(1U << (7 - x));
      if ((value & 2U) != 0) tile[8 + y] |= static_cast<std::uint8_t>(1U << (7 - x));
      break;
    case TileKind::TwoBitInterleaved:
      if ((value & 1U) != 0) tile[y * 2] |= static_cast<std::uint8_t>(1U << (7 - x));
      if ((value & 2U) != 0) tile[y * 2 + 1] |= static_cast<std::uint8_t>(1U << (7 - x));
      break;
  }
}

/** 调色板里第 index 种颜色；1 位格式的 1 对应第 3 种。 */
const std::array<std::uint8_t, 3>& colorOf(const TilePalette& palette, const TileFormat& format, unsigned index) { return palette[format.kind == TileKind::OneBit && index == 1U ? 3U : index]; }

}  // namespace

std::size_t TileFormat::bytesPerTile() const { return kind == TileKind::OneBit ? static_cast<std::size_t>(tileWidth / 8) * tileHeight : 16; }

TilePalette defaultTilePalette() { return TilePalette{{{0x00, 0x00, 0x00}, {0x55, 0x55, 0x55}, {0xAA, 0xAA, 0xAA}, {0xFF, 0xFF, 0xFF}}}; }

TileImage renderTiles(std::span<const std::uint8_t> bytes, const TileFormat& format, unsigned columns, const TilePalette& palette, unsigned scale) {
  checkFormat(format);
  if (columns == 0 || scale == 0 || scale > MAX_SCALE) invalid("columns 要大于 0，scale 要在 1 到 16 之间");
  const std::size_t perTile = format.bytesPerTile();
  const std::uint64_t tiles = (bytes.size() + perTile - 1) / perTile;
  if (tiles == 0) invalid("没有可画的图块");
  const std::uint64_t usedColumns = std::min<std::uint64_t>(columns, tiles);
  const std::uint64_t rows = (tiles + usedColumns - 1) / usedColumns;
  const std::uint64_t width = usedColumns * format.tileWidth * scale;
  const std::uint64_t height = rows * format.tileHeight * scale;
  if (width > MAX_SIDE || height > MAX_SIDE) invalid("图片会超过 16384×16384，请缩小范围、增大 columns 或减小 scale");
  TileImage image;
  image.width = static_cast<std::uint32_t>(width);
  image.height = static_cast<std::uint32_t>(height);
  image.tiles = tiles;
  image.rgba.assign(static_cast<std::size_t>(width * height * 4), 255);
  // 没有图块的空位填第 0 种颜色，导入时它们还原成 0
  for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(width * height); ++pixel) {
    image.rgba[pixel * 4] = palette[0][0];
    image.rgba[pixel * 4 + 1] = palette[0][1];
    image.rgba[pixel * 4 + 2] = palette[0][2];
  }
  std::vector<std::uint8_t> tile(perTile);
  for (std::uint64_t index = 0; index < tiles; ++index) {
    std::fill(tile.begin(), tile.end(), std::uint8_t{0});
    const std::size_t start = static_cast<std::size_t>(index) * perTile;
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(start), std::min(perTile, bytes.size() - start), tile.begin());
    const std::uint64_t originX = (index % usedColumns) * format.tileWidth * scale;
    const std::uint64_t originY = (index / usedColumns) * format.tileHeight * scale;
    for (unsigned y = 0; y < format.tileHeight; ++y) {
      for (unsigned x = 0; x < format.tileWidth; ++x) {
        const auto& color = colorOf(palette, format, pixelAt(tile.data(), format, x, y));
        for (unsigned dy = 0; dy < scale; ++dy) {
          std::uint8_t* out = image.rgba.data() + static_cast<std::size_t>(((originY + y * scale + dy) * width + originX + x * scale) * 4);
          for (unsigned dx = 0; dx < scale; ++dx, out += 4) {
            out[0] = color[0];
            out[1] = color[1];
            out[2] = color[2];
          }
        }
      }
    }
  }
  return image;
}

std::vector<std::uint8_t> parseTiles(std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height, const TileFormat& format, const TilePalette& palette, unsigned scale) {
  checkFormat(format);
  if (scale == 0 || scale > MAX_SCALE) invalid("scale 要在 1 到 16 之间");
  const unsigned cellWidth = format.tileWidth * scale;
  const unsigned cellHeight = format.tileHeight * scale;
  if (width == 0 || height == 0 || width % cellWidth != 0 || height % cellHeight != 0) {
    invalid("图片大小 " + std::to_string(width) + "×" + std::to_string(height) + " 不是图块尺寸（" + std::to_string(cellWidth) + "×" + std::to_string(cellHeight) + "，已含 scale）的整数倍");
  }
  const std::size_t perTile = format.bytesPerTile();
  const std::size_t columns = width / cellWidth;
  const std::size_t rows = height / cellHeight;
  std::vector<std::uint8_t> bytes(columns * rows * perTile, 0);
  const unsigned colors = format.colors();
  for (std::size_t index = 0; index < columns * rows; ++index) {
    std::uint8_t* tile = bytes.data() + index * perTile;
    const std::size_t originX = (index % columns) * cellWidth;
    const std::size_t originY = (index / columns) * cellHeight;
    for (unsigned y = 0; y < format.tileHeight; ++y) {
      for (unsigned x = 0; x < format.tileWidth; ++x) {
        const std::uint8_t* pixel = rgba.data() + ((originY + y * scale) * width + originX + x * scale) * 4;
        unsigned best = 0;
        if (pixel[3] >= 128) {
          long bestDistance = -1;
          for (unsigned candidate = 0; candidate < colors; ++candidate) {
            const auto& color = colorOf(palette, format, candidate);
            const long dr = static_cast<long>(pixel[0]) - color[0];
            const long dg = static_cast<long>(pixel[1]) - color[1];
            const long db = static_cast<long>(pixel[2]) - color[2];
            const long distance = dr * dr + dg * dg + db * db;
            if (bestDistance < 0 || distance < bestDistance) {
              bestDistance = distance;
              best = candidate;
            }
          }
        }
        setPixel(tile, format, x, y, best);
      }
    }
  }
  return bytes;
}

}  // namespace ember::logic::inspector
