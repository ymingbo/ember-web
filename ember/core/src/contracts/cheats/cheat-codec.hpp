/*
 * ------------------------------------------------------------------------
 * 名称：cheat-codec.hpp
 * 说明：cheats 契约：金手指文件的编码与解码，把金手指表与文件文本互相转换。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：文件的格式由实现决定（JSON 文本在 infra/cheats）；解码的内容是不可信输入，
 *       不合格的项跳过并计数，整个文件不是金手指文件时返回空。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "contracts/cheats/cheat-service.hpp"

namespace ember::contracts::cheats {

/** 解码出来的金手指：编号没有意义。 */
struct DecodedCheatFile {
  std::vector<CheatEntry> cheats;
  /** 不合格而跳过的项数。 */
  std::size_t skipped{0};
};

/** 金手指文件的编码与解码。 */
class CheatCodec {
 public:
  virtual ~CheatCodec() = default;

  /** 把金手指表编码成文件文本（编号不写）。 */
  [[nodiscard]] virtual std::string encode(const std::vector<CheatEntry>& cheats) const = 0;

  /** 把文件文本解码成金手指表；不是金手指文件（不是 JSON、格式名或版本不对）时返回空。 */
  [[nodiscard]] virtual std::optional<DecodedCheatFile> decode(const std::string& text) const = 0;
};

}  // namespace ember::contracts::cheats
