/*
 * ------------------------------------------------------------------------
 * 名称：png-decoder.cpp
 * 说明：PNG 解码的实现，见 png-decoder.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "infra/output/png-decoder.hpp"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

#include <miniz.h>

#include "contracts/output/screenshot-service.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::infra::output {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::output;

namespace {

constexpr std::uint32_t MAX_SIDE = 8192;
constexpr std::uint8_t SIGNATURE[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

[[noreturn]] void bad(const std::string& message) { throw shared::CoreError(api::ERROR_FILE_FAILED, trf("不能读取这个 PNG：{message}", {{"message", message}})); }

std::uint32_t readBe32(std::span<const std::uint8_t> bytes, std::size_t offset) {
  return (static_cast<std::uint32_t>(bytes[offset]) << 24) | (static_cast<std::uint32_t>(bytes[offset + 1]) << 16) | (static_cast<std::uint32_t>(bytes[offset + 2]) << 8) | bytes[offset + 3];
}

/** Paeth 预测。 */
std::uint8_t paeth(int left, int up, int upLeft) {
  const int estimate = left + up - upLeft;
  const int distanceLeft = std::abs(estimate - left);
  const int distanceUp = std::abs(estimate - up);
  const int distanceUpLeft = std::abs(estimate - upLeft);
  if (distanceLeft <= distanceUp && distanceLeft <= distanceUpLeft) return static_cast<std::uint8_t>(left);
  return static_cast<std::uint8_t>(distanceUp <= distanceUpLeft ? up : upLeft);
}

/**
 * 一个像素里第 index 个样本（位深 1 到 16）；16 位取高字节，
 * 低于 8 位的按 0..255 展开用 scaled 为 false 时保持原值。
 */
std::uint32_t sampleAt(const std::uint8_t* row, std::size_t index, int depth) {
  if (depth == 8) return row[index];
  if (depth == 16) return row[index * 2];
  const std::size_t bit = index * static_cast<std::size_t>(depth);
  const int shift = 8 - depth - static_cast<int>(bit % 8);
  return (row[bit / 8] >> shift) & ((1U << depth) - 1U);
}

/** 低位深的灰度样本展开成 0 到 255。 */
std::uint8_t expand(std::uint32_t value, int depth) {
  if (depth >= 8) return static_cast<std::uint8_t>(value);
  return static_cast<std::uint8_t>(value * 255U / ((1U << depth) - 1U));
}

}  // namespace

api::DecodedImage decodePngToRgba(std::span<const std::uint8_t> png) {
  if (png.size() < 8 || !std::equal(std::begin(SIGNATURE), std::end(SIGNATURE), png.begin())) bad(tr("文件开头不是 PNG 标记"));
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  int depth = 0;
  int colorType = -1;
  std::vector<std::uint8_t> palette;
  std::vector<std::uint8_t> transparency;
  std::vector<std::uint8_t> compressed;
  bool sawHeader = false;
  std::size_t pos = 8;
  while (pos + 12 <= png.size()) {
    const std::uint32_t length = readBe32(png, pos);
    const std::string type(reinterpret_cast<const char*>(png.data() + pos + 4), 4);
    if (length > png.size() - pos - 12) bad(tr("数据块超出文件范围"));
    const std::uint8_t* data = png.data() + pos + 8;
    if (type == "IHDR") {
      if (length < 13) bad(tr("IHDR 不完整"));
      width = readBe32(png, pos + 8);
      height = readBe32(png, pos + 12);
      depth = data[8];
      colorType = data[9];
      if (data[12] != 0) bad(tr("不支持隔行扫描的 PNG"));
      sawHeader = true;
    } else if (type == "PLTE") {
      palette.assign(data, data + length);
    } else if (type == "tRNS") {
      transparency.assign(data, data + length);
    } else if (type == "IDAT") {
      compressed.insert(compressed.end(), data, data + length);
    } else if (type == "IEND") {
      break;
    }
    pos += 12 + static_cast<std::size_t>(length);
  }
  if (!sawHeader || compressed.empty()) bad(tr("缺少图像数据"));
  if (width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE) bad(tr("图片尺寸要在 1 到 8192 之间"));
  int channels = 0;
  switch (colorType) {
    case 0:
    case 3:
      channels = 1;
      break;
    case 2:
      channels = 3;
      break;
    case 4:
      channels = 2;
      break;
    case 6:
      channels = 4;
      break;
    default:
      bad(tr("不认识的颜色类型"));
  }
  const bool depthOk = (colorType == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) || (colorType == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
                       ((colorType == 2 || colorType == 4 || colorType == 6) && (depth == 8 || depth == 16));
  if (!depthOk) bad(tr("不支持的位深"));
  if (colorType == 3 && palette.size() < 3) bad(tr("缺少调色板"));

  std::size_t rawSize = 0;
  void* raw = tinfl_decompress_mem_to_heap(compressed.data(), compressed.size(), &rawSize, TINFL_FLAG_PARSE_ZLIB_HEADER);
  if (raw == nullptr) bad(tr("图像数据解压失败"));
  std::vector<std::uint8_t> pixels(static_cast<const std::uint8_t*>(raw), static_cast<const std::uint8_t*>(raw) + rawSize);
  mz_free(raw);

  const std::size_t bitsPerPixel = static_cast<std::size_t>(channels) * static_cast<std::size_t>(depth);
  const std::size_t stride = (static_cast<std::size_t>(width) * bitsPerPixel + 7) / 8;
  const std::size_t unit = std::max<std::size_t>(1, bitsPerPixel / 8);
  if (pixels.size() < (stride + 1) * height) bad(tr("图像数据不完整"));

  // 反滤波：每行开头一个字节说明滤波方式
  std::vector<std::uint8_t> previous(stride, 0);
  std::vector<std::uint8_t> current(stride, 0);
  api::DecodedImage image;
  image.width = width;
  image.height = height;
  image.rgba.assign(static_cast<std::size_t>(width) * height * 4, 255);
  for (std::uint32_t y = 0; y < height; ++y) {
    const std::uint8_t* line = pixels.data() + static_cast<std::size_t>(y) * (stride + 1);
    const std::uint8_t filter = line[0];
    for (std::size_t x = 0; x < stride; ++x) {
      const int left = x >= unit ? current[x - unit] : 0;
      const int up = previous[x];
      const int upLeft = x >= unit ? previous[x - unit] : 0;
      int value = line[x + 1];
      switch (filter) {
        case 0:
          break;
        case 1:
          value += left;
          break;
        case 2:
          value += up;
          break;
        case 3:
          value += (left + up) / 2;
          break;
        case 4:
          value += paeth(left, up, upLeft);
          break;
        default:
          bad(tr("不认识的滤波方式"));
      }
      current[x] = static_cast<std::uint8_t>(value);
    }
    std::uint8_t* out = image.rgba.data() + static_cast<std::size_t>(y) * width * 4;
    for (std::uint32_t x = 0; x < width; ++x, out += 4) {
      const std::size_t base = static_cast<std::size_t>(x) * static_cast<std::size_t>(channels);
      if (colorType == 3) {
        const std::uint32_t index = sampleAt(current.data(), base, depth);
        if (index * 3 + 2 >= palette.size()) bad(tr("调色板编号超出范围"));
        out[0] = palette[index * 3];
        out[1] = palette[index * 3 + 1];
        out[2] = palette[index * 3 + 2];
        out[3] = index < transparency.size() ? transparency[index] : 255;
      } else if (colorType == 0 || colorType == 4) {
        const std::uint8_t gray = expand(sampleAt(current.data(), base, depth), depth);
        out[0] = out[1] = out[2] = gray;
        out[3] = colorType == 4 ? expand(sampleAt(current.data(), base + 1, depth), depth) : 255;
      } else {
        out[0] = expand(sampleAt(current.data(), base, depth), depth);
        out[1] = expand(sampleAt(current.data(), base + 1, depth), depth);
        out[2] = expand(sampleAt(current.data(), base + 2, depth), depth);
        out[3] = colorType == 6 ? expand(sampleAt(current.data(), base + 3, depth), depth) : 255;
      }
    }
    std::swap(previous, current);
  }
  return image;
}

}  // namespace ember::infra::output
