/*
 * ------------------------------------------------------------------------
 * 名称：cheat-rules.cpp
 * 说明：金手指内容的检查，见 cheat-rules.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/cheats/cheat-rules.hpp"

#include "logic/cheats/cheat-list-text.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::logic::cheats {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::cheats;

std::uint32_t maxCheatValue(unsigned width) { return width >= 4 ? 0xFFFFFFFFU : (1U << (width * 8U)) - 1U; }

void normalizeCheatSpec(api::CheatSpec& spec) {
  spec.name = std::string(limitCheatName(spec.name));
  if (spec.code.size() > kCheatCodeLimit) spec.code.resize(kCheatCodeLimit);
}

std::optional<std::string> checkCheatSpec(const api::CheatSpec& spec) {
  if (spec.width != 1 && spec.width != 2 && spec.width != 4) return tr("字节数只能是 1、2 或 4");
  if (spec.kind == api::CheatKind::Patch && spec.width != 1) return tr("补丁只能改一个字节");
  if (spec.kind == api::CheatKind::Freeze && spec.compare.has_value()) return tr("比较值只对补丁有效");
  if (spec.value > maxCheatValue(spec.width)) return trf("值超出 {width} 个字节能表示的范围", {{"width", spec.width}});
  if (static_cast<unsigned>(spec.address) + spec.width > 0x10000U) return tr("地址加字节数超出了 $FFFF");
  return std::nullopt;
}

bool sameCheat(const api::CheatSpec& left, const api::CheatSpec& right) {
  return left.kind == right.kind && left.address == right.address && left.value == right.value && left.width == right.width && left.compare == right.compare;
}

}  // namespace ember::logic::cheats
