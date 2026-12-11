/*
 * ------------------------------------------------------------------------
 * 名称：json-cheat-codec.hpp
 * 说明：金手指文件编码与解码的 JSON 实现，文件格式是：
 *       {"format":"ember-cheats","version":1,"cheats":[{...}]}，
 *       每一项 {...} 里是 kind、address、value、width、compare、name、code、enabled。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：解码时每一项只检查字段的类型与能不能装进数据结构，
 *       内容是否合格（字节数、值的范围等）由金手指服务检查。
 * ------------------------------------------------------------------------
 */

#pragma once

#include "contracts/cheats/cheat-codec.hpp"

namespace ember::infra::cheats {

/** 金手指文件的 JSON 编解码。 */
class JsonCheatCodec final : public contracts::cheats::CheatCodec {
 public:
  [[nodiscard]] std::string encode(const std::vector<contracts::cheats::CheatEntry>& cheats) const override;
  [[nodiscard]] std::optional<contracts::cheats::DecodedCheatFile> decode(const std::string& text) const override;
};

}  // namespace ember::infra::cheats
