/*
 * ------------------------------------------------------------------------
 * 名称：ppu-view.hpp
 * 说明：PPU 内容的渲染：把图案表、名称表、精灵与调色板画成 RGBA 图像，供研究图形用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：纯数据处理，不读主机；输入由调用方读好交进来。只支持 FC 结构的 PPU（8×8 图块、
 *       两个位平面、名称表加属性表、32 字节调色板、64 个精灵）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ember::logic::inspector {

/** 渲染需要的 PPU 内容快照。 */
struct PpuViewInput {
  /** PPU 总线 $0000-$3FFF 的内容（0x4000 字节）。 */
  std::vector<std::uint8_t> memory;
  /** OAM（256 字节）；没有时为空。 */
  std::vector<std::uint8_t> oam;
  /** 64 个颜色，每项小端整数 0xAABBGGRR。 */
  std::vector<std::uint32_t> colors;
  /** 背景用 $1000 起的图案表。 */
  bool backgroundHigh{false};
  /** 8×8 精灵用 $1000 起的图案表。 */
  bool spritesHigh{false};
  /** 精灵是 8×16。 */
  bool tallSprites{false};
};

/** 渲染出的图像与说明。 */
struct PpuViewImage {
  std::uint32_t width{0};
  std::uint32_t height{0};
  /** 每像素 4 字节，内存顺序 R、G、B、A。 */
  std::vector<std::uint8_t> rgba;
  /** 文字说明（精灵表、调色板内容）；没有时为空。 */
  std::string text;
};

/**
 * 两个图案表并排（共 256×128 像素），用第 palette 号调色板（0 到 3 背景，
 * 4 到 7 精灵）上色；scale 是整数放大倍数。
 */
[[nodiscard]] PpuViewImage renderPatternTables(const PpuViewInput& input, unsigned palette, unsigned scale);

/** 四个名称表（2×2 排列，共 512×480 像素），按属性表选调色板。 */
[[nodiscard]] PpuViewImage renderNameTables(const PpuViewInput& input, unsigned scale);

/** 64 个精灵排成 8×8 的格子，每格 8×8 或 8×16 像素，附每个精灵的位置、图块与属性。 */
[[nodiscard]] PpuViewImage renderSprites(const PpuViewInput& input, unsigned scale);

/**
 * 32 个调色板项：上一行背景 16 个，下一行精灵 16 个，每个色块 16×16 像素，附各项的颜色号与 RGB。
 */
[[nodiscard]] PpuViewImage renderPalette(const PpuViewInput& input, unsigned scale);

}  // namespace ember::logic::inspector
