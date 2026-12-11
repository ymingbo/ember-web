/*
 * ------------------------------------------------------------------------
 * 名称：json-movie-codec.hpp
 * 说明：录像文件编码与解码的 JSON 实现：文件是 JSON 文本，
 *       由 format、version、frames 与 events 组成。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：每条记录 f（帧号）、kind（key、mouse、gamepad、pad）
 *       与各自的字段；解码对不合格的内容抛出 inspector.invalidMovie。
 * ------------------------------------------------------------------------
 */

#pragma once

#include "contracts/inspector/movie-codec.hpp"

namespace ember::infra::inspector {

/** 录像文件的 JSON 编码与解码。 */
class JsonMovieCodec final : public contracts::inspector::MovieCodec {
 public:
  [[nodiscard]] std::vector<std::uint8_t> encode(const contracts::runtime::MovieData& movie) const override;
  [[nodiscard]] contracts::runtime::MovieData decode(std::span<const std::uint8_t> bytes) const override;
};

}  // namespace ember::infra::inspector
