/*
 * ------------------------------------------------------------------------
 * 名称：ppu-view.cpp
 * 说明：PPU 内容的渲染的实现，见 ppu-view.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/ppu-view.hpp"

#include <algorithm>
#include <array>

namespace ember::logic::inspector {

namespace {

constexpr std::size_t PALETTE_BASE = 0x3F00;
constexpr std::size_t SPRITE_PALETTE_BASE = 0x3F10;

/** 一个调色板项（$3F00 起的偏移 0 到 31）对应的颜色。 */
std::uint32_t paletteColor(const PpuViewInput& input, std::size_t entry) {
  const std::size_t color = input.memory[PALETTE_BASE + entry] & 0x3FU;
  return color < input.colors.size() ? input.colors[color] : 0xFF000000U;
}

/** 在 rgba 里画一个放大 scale 倍的像素。 */
void putPixel(PpuViewImage& image, unsigned scale, unsigned x, unsigned y, std::uint32_t color) {
  for (unsigned dy = 0; dy < scale; ++dy) {
    for (unsigned dx = 0; dx < scale; ++dx) {
      const std::size_t offset = (static_cast<std::size_t>(y * scale + dy) * image.width + (x * scale + dx)) * 4U;
      image.rgba[offset] = static_cast<std::uint8_t>(color & 0xFFU);
      image.rgba[offset + 1] = static_cast<std::uint8_t>((color >> 8) & 0xFFU);
      image.rgba[offset + 2] = static_cast<std::uint8_t>((color >> 16) & 0xFFU);
      image.rgba[offset + 3] = 0xFF;
    }
  }
}

PpuViewImage blankImage(unsigned logicalWidth, unsigned logicalHeight, unsigned scale) {
  PpuViewImage image;
  image.width = logicalWidth * scale;
  image.height = logicalHeight * scale;
  image.rgba.assign(static_cast<std::size_t>(image.width) * image.height * 4U, 0);
  return image;
}

/** 图案表里一个图块一行的 8 个像素值（0 到 3）。 */
std::array<std::uint8_t, 8> tileRow(const PpuViewInput& input, std::size_t tileAddress, unsigned row) {
  const std::uint8_t low = input.memory[(tileAddress + row) & 0x3FFFU];
  const std::uint8_t high = input.memory[(tileAddress + row + 8) & 0x3FFFU];
  std::array<std::uint8_t, 8> pixels{};
  for (unsigned x = 0; x < 8; ++x) pixels[x] = static_cast<std::uint8_t>((((high >> (7 - x)) & 1U) << 1) | ((low >> (7 - x)) & 1U));
  return pixels;
}

/** 调色板组（0 到 7）里第 index 个颜色；0 号一律用 $3F00 的全局背景色。 */
std::uint32_t groupColor(const PpuViewInput& input, unsigned group, unsigned index) {
  if (index == 0) return paletteColor(input, 0);
  const std::size_t base = group < 4 ? group * 4U : 16U + (group - 4U) * 4U;
  return paletteColor(input, base + index);
}

/** 画一个图块；flipH、flipV 是镜像。 */
void drawTile(PpuViewImage& image, unsigned scale, const PpuViewInput& input, std::size_t tileAddress, unsigned group, unsigned left, unsigned top, bool flipH, bool flipV) {
  for (unsigned row = 0; row < 8; ++row) {
    const auto pixels = tileRow(input, tileAddress, flipV ? 7 - row : row);
    for (unsigned x = 0; x < 8; ++x) putPixel(image, scale, left + x, top + row, groupColor(input, group, pixels[flipH ? 7 - x : x]));
  }
}

std::string hex2(unsigned value) {
  static constexpr char DIGITS[] = "0123456789ABCDEF";
  return std::string{'$', DIGITS[(value >> 4) & 0xF], DIGITS[value & 0xF]};
}

std::string rgbText(std::uint32_t color) {
  std::string text = "#";
  static constexpr char DIGITS[] = "0123456789ABCDEF";
  for (const unsigned shift : {0U, 8U, 16U}) {
    const unsigned part = (color >> shift) & 0xFFU;
    text += DIGITS[part >> 4];
    text += DIGITS[part & 0xF];
  }
  return text;
}

}  // namespace

PpuViewImage renderPatternTables(const PpuViewInput& input, unsigned palette, unsigned scale) {
  PpuViewImage image = blankImage(256, 128, scale);
  for (unsigned table = 0; table < 2; ++table) {
    for (unsigned tile = 0; tile < 256; ++tile) {
      drawTile(image, scale, input, table * 0x1000U + tile * 16U, palette & 7U, table * 128U + (tile % 16U) * 8U, (tile / 16U) * 8U, false, false);
    }
  }
  return image;
}

PpuViewImage renderNameTables(const PpuViewInput& input, unsigned scale) {
  PpuViewImage image = blankImage(512, 480, scale);
  const std::size_t patternBase = input.backgroundHigh ? 0x1000U : 0U;
  for (unsigned table = 0; table < 4; ++table) {
    const std::size_t base = 0x2000U + table * 0x400U;
    for (unsigned ty = 0; ty < 30; ++ty) {
      for (unsigned tx = 0; tx < 32; ++tx) {
        const unsigned tile = input.memory[base + ty * 32U + tx];
        const unsigned attribute = input.memory[base + 0x3C0U + (ty / 4U) * 8U + tx / 4U];
        const unsigned group = (attribute >> ((((ty / 2U) & 1U) << 2) | (((tx / 2U) & 1U) << 1))) & 3U;
        drawTile(image, scale, input, patternBase + tile * 16U, group, (table % 2U) * 256U + tx * 8U, (table / 2U) * 240U + ty * 8U, false, false);
      }
    }
  }
  return image;
}

PpuViewImage renderSprites(const PpuViewInput& input, unsigned scale) {
  const unsigned cellHeight = input.tallSprites ? 16U : 8U;
  PpuViewImage image = blankImage(64, 8 * cellHeight, scale);
  if (input.oam.size() < 256) return image;
  for (unsigned index = 0; index < 64; ++index) {
    const unsigned y = input.oam[index * 4U];
    const unsigned tile = input.oam[index * 4U + 1U];
    const unsigned attribute = input.oam[index * 4U + 2U];
    const unsigned x = input.oam[index * 4U + 3U];
    const bool flipH = (attribute & 0x40U) != 0;
    const bool flipV = (attribute & 0x80U) != 0;
    const unsigned group = 4U + (attribute & 3U);
    const unsigned left = (index % 8U) * 8U;
    const unsigned top = (index / 8U) * cellHeight;
    if (input.tallSprites) {
      const std::size_t base = (tile & 1U) != 0 ? 0x1000U : 0U;
      const std::size_t first = base + (tile & 0xFEU) * 16U;
      drawTile(image, scale, input, first + (flipV ? 16U : 0U), group, left, top, flipH, flipV);
      drawTile(image, scale, input, first + (flipV ? 0U : 16U), group, left, top + 8U, flipH, flipV);
    } else {
      drawTile(image, scale, input, (input.spritesHigh ? 0x1000U : 0U) + tile * 16U, group, left, top, flipH, flipV);
    }
    image.text += "#" + std::to_string(index) + "  x=" + std::to_string(x) + " y=" + std::to_string(y + 1U) + "  图块 " + hex2(tile) + "  调色板 " + std::to_string(attribute & 3U) + ((attribute & 0x20U) != 0 ? "  在背景后" : "  在背景前") + (flipH ? "  水平翻转" : "") + (flipV ? "  垂直翻转" : "");
    if (y >= 0xEF) image.text += "  （隐藏在屏幕下方）";
    image.text += "\n";
  }
  if (!image.text.empty()) image.text.pop_back();
  return image;
}

PpuViewImage renderPalette(const PpuViewInput& input, unsigned scale) {
  constexpr unsigned SWATCH = 16;
  PpuViewImage image = blankImage(16 * SWATCH, 2 * SWATCH, scale);
  for (unsigned entry = 0; entry < 32; ++entry) {
    const std::uint32_t color = paletteColor(input, entry);
    const unsigned left = (entry % 16U) * SWATCH;
    const unsigned top = (entry / 16U) * SWATCH;
    for (unsigned y = 0; y < SWATCH; ++y) {
      for (unsigned x = 0; x < SWATCH; ++x) putPixel(image, scale, left + x, top + y, color);
    }
  }
  for (unsigned group = 0; group < 8; ++group) {
    const std::size_t base = group < 4 ? group * 4U : 16U + (group - 4U) * 4U;
    image.text += std::string(group < 4 ? "背景 " : "精灵 ") + std::to_string(group % 4U) + "（$" + hex2(static_cast<unsigned>(PALETTE_BASE + base) >> 8).substr(1) + hex2(static_cast<unsigned>(PALETTE_BASE + base) & 0xFFU).substr(1) + "）：";
    for (unsigned index = 0; index < 4; ++index) {
      const unsigned color = input.memory[PALETTE_BASE + base + index] & 0x3FU;
      image.text += hex2(color) + "=" + rgbText(paletteColor(input, base + index)) + (index < 3 ? "  " : "");
    }
    image.text += "\n";
  }
  if (!image.text.empty()) image.text.pop_back();
  return image;
}

}  // namespace ember::logic::inspector
