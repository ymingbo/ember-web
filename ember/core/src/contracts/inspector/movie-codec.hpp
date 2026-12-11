/*
 * ------------------------------------------------------------------------
 * 名称：movie-codec.hpp
 * 说明：inspector 契约：录像文件的编码与解码，把录像（按帧号排列的输入记录）与文件内容互相转换。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：文件的格式由实现决定（JSON 文本在 infra/inspector）；
 *       解码的内容是不可信输入，不合格时抛出 inspector.invalidMovie。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "contracts/runtime/runtime-service.hpp"

namespace ember::contracts::inspector {

/** 录像文件的编码与解码。 */
class MovieCodec {
 public:
  virtual ~MovieCodec() = default;

  /** 把录像编码成文件内容。 */
  [[nodiscard]] virtual std::vector<std::uint8_t> encode(const runtime::MovieData& movie) const = 0;

  /**
   * 把文件内容解码成录像，记录按帧号升序（同一帧里保持文件里的顺序）。
   * @throws shared::CoreError inspector.invalidMovie。
   */
  [[nodiscard]] virtual runtime::MovieData decode(std::span<const std::uint8_t> bytes) const = 0;
};

}  // namespace ember::contracts::inspector
