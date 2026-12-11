/*
 * ------------------------------------------------------------------------
 * 名称：png-decoder.hpp
 * 说明：PNG 解码：把 PNG 字节解成 RGBA 像素，供调试工具读取图片（图块导入等）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：用 miniz 解压；支持非隔行的灰度、调色板、RGB、灰度加透明、RGBA，位深 1 到 16。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <span>

#include "contracts/output/debug-file-writer.hpp"

namespace ember::infra::output {

/**
 * 把 PNG 字节解码成 RGBA 像素。
 * @throws shared::CoreError output.fileFailed（不是有效的 PNG、隔行扫描或尺寸超出 8192×8192）。
 */
[[nodiscard]] contracts::output::DecodedImage decodePngToRgba(std::span<const std::uint8_t> png);

}  // namespace ember::infra::output
