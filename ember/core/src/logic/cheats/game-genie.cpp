/*
 * ------------------------------------------------------------------------
 * 名称：game-genie.cpp
 * 说明：Game Genie 码的解码，见 game-genie.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/cheats/game-genie.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace ember::logic::cheats {

namespace {

/** 字母表：下标就是这个字母代表的 4 位数。 */
constexpr std::string_view LETTERS = "APZLGITYEOXUKSVN";

}  // namespace

std::optional<contracts::cheats::DecodedCheatCode> decodeGameGenie(std::string_view code) {
  std::array<std::uint8_t, 8> nibbles{};
  std::size_t count = 0;
  for (const char raw : code) {
    if (raw == ' ' || raw == '-') continue;
    const char upper = raw >= 'a' && raw <= 'z' ? static_cast<char>(raw - 'a' + 'A') : raw;
    const auto position = LETTERS.find(upper);
    if (position == std::string_view::npos || count >= nibbles.size()) return std::nullopt;
    nibbles[count++] = static_cast<std::uint8_t>(position);
  }
  if (count != 6 && count != 8) return std::nullopt;

  const auto n = [&](std::size_t index) { return static_cast<unsigned>(nibbles[index]); };
  contracts::cheats::DecodedCheatCode decoded;
  const unsigned address = 0x8000U | ((n(3) & 7U) << 12) | ((n(5) & 7U) << 8) | ((n(4) & 8U) << 8) | ((n(2) & 7U) << 4) | ((n(1) & 8U) << 4) | (n(4) & 7U) | (n(3) & 8U);
  unsigned value = ((n(1) & 7U) << 4) | ((n(0) & 8U) << 4) | (n(0) & 7U);
  if (count == 6) {
    value |= n(5) & 8U;
  } else {
    value |= n(7) & 8U;
    decoded.compare = static_cast<std::uint8_t>(((n(7) & 7U) << 4) | ((n(6) & 8U) << 4) | (n(6) & 7U) | (n(5) & 8U));
  }
  decoded.kind = contracts::cheats::CheatKind::Patch;
  decoded.address = static_cast<std::uint16_t>(address);
  decoded.value = value;
  decoded.width = 1;
  return decoded;
}

}  // namespace ember::logic::cheats
