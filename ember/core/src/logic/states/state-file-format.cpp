/*
 * ------------------------------------------------------------------------
 * 名称：state-file-format.cpp
 * 说明：即时存档文件（.es）的格式的实现，见 state-file-format.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "logic/states/state-file-format.hpp"

#include <cstring>

namespace ember::logic::states {

namespace {

constexpr char MAGIC[4] = {'E', 'M', 'S', 'T'};
constexpr std::uint32_t VERSION = 2;
constexpr std::size_t MAX_IDENTITY = 256;

/** 制式字段允许的取值。 */
bool validRegion(const std::string& region) { return region.empty() || region == "auto" || region == "ntsc" || region == "pal" || region == "dendy"; }

void put(std::vector<std::uint8_t>& out, std::uint64_t value, unsigned bytes) {
  for (unsigned index = 0; index < bytes; ++index) out.push_back(static_cast<std::uint8_t>((value >> (8 * index)) & 0xFFU));
}

/** 读小端整数；越界时返回空。 */
std::optional<std::uint64_t> take(std::span<const std::uint8_t> bytes, std::size_t& at, unsigned count) {
  if (at > bytes.size() || bytes.size() - at < count) return std::nullopt;
  std::uint64_t value = 0;
  for (unsigned index = 0; index < count; ++index) value |= static_cast<std::uint64_t>(bytes[at + index]) << (8 * index);
  at += count;
  return value;
}

}  // namespace

std::vector<std::uint8_t> encodeStateFile(const StateFileContent& content) {
  std::vector<std::uint8_t> out;
  out.reserve(content.machine.size() + content.identity.size() + 48);
  out.insert(out.end(), MAGIC, MAGIC + 4);
  put(out, VERSION, 4);
  put(out, content.identity.size(), 2);
  out.insert(out.end(), content.identity.begin(), content.identity.end());
  put(out, content.region.size(), 1);
  out.insert(out.end(), content.region.begin(), content.region.end());
  put(out, content.savedAt, 8);
  put(out, content.frame, 8);
  put(out, content.machine.size(), 8);
  out.insert(out.end(), content.machine.begin(), content.machine.end());
  return out;
}

std::optional<StateFileContent> decodeStateFile(std::span<const std::uint8_t> bytes) {
  if (bytes.size() < 4 || std::memcmp(bytes.data(), MAGIC, 4) != 0) return std::nullopt;
  std::size_t at = 4;
  const auto version = take(bytes, at, 4);
  if (!version || *version != VERSION) return std::nullopt;
  const auto identityLength = take(bytes, at, 2);
  if (!identityLength || *identityLength > MAX_IDENTITY || bytes.size() - at < *identityLength) return std::nullopt;
  StateFileContent content;
  content.identity.assign(reinterpret_cast<const char*>(bytes.data() + at), static_cast<std::size_t>(*identityLength));
  at += static_cast<std::size_t>(*identityLength);
  const auto regionLength = take(bytes, at, 1);
  if (!regionLength || bytes.size() - at < *regionLength) return std::nullopt;
  content.region.assign(reinterpret_cast<const char*>(bytes.data() + at), static_cast<std::size_t>(*regionLength));
  at += static_cast<std::size_t>(*regionLength);
  if (!validRegion(content.region)) return std::nullopt;
  const auto savedAt = take(bytes, at, 8);
  const auto frame = take(bytes, at, 8);
  const auto size = take(bytes, at, 8);
  if (!savedAt || !frame || !size || bytes.size() - at != *size) return std::nullopt;
  content.savedAt = *savedAt;
  content.frame = *frame;
  content.machine.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end());
  return content;
}

}  // namespace ember::logic::states
