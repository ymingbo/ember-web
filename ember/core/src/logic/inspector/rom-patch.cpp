/*
 * ------------------------------------------------------------------------
 * 名称：rom-patch.cpp
 * 说明：ROM 补丁文件：IPS、BPS 两种格式的生成与应用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/rom-patch.hpp"

#include <algorithm>
#include <cstddef>
#include <string>

#include "contracts/inspector/inspector-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/hash/crc32.hpp"

namespace ember::logic::inspector {

namespace api = contracts::inspector;

namespace {

[[noreturn]] void invalid(const std::string& message) { throw shared::CoreError(api::ERROR_INVALID_PATCH, message); }

/** IPS 文件开头与结尾的标记。 */
constexpr char IPS_HEADER[] = "PATCH";
constexpr char IPS_FOOTER[] = "EOF";
/** IPS 里偏移恰好是 "EOF"（0x454F46）的记录会被当成结尾，生成时要避开。 */
constexpr std::size_t IPS_EOF_OFFSET = 0x454F46;
/** IPS 能表示的最大偏移加一（3 字节）。 */
constexpr std::size_t IPS_LIMIT = 0x1000000;
/** 一条 IPS 记录的最大数据量（2 字节）。 */
constexpr std::size_t IPS_MAX_RECORD = 0xFFFF;
/** 两处改动之间相隔不超过这么多个相同字节时并成一条记录。 */
constexpr std::size_t IPS_MERGE_GAP = 6;
/** BPS 文件开头的标记。 */
constexpr char BPS_HEADER[] = "BPS1";

void appendText(std::vector<std::uint8_t>& out, const char* text, std::size_t length) { out.insert(out.end(), text, text + length); }

/** BPS 的可变长整数编码。 */
void appendVarint(std::vector<std::uint8_t>& out, std::uint64_t value) {
  for (;;) {
    const auto part = static_cast<std::uint8_t>(value & 0x7F);
    value >>= 7;
    if (value == 0) {
      out.push_back(static_cast<std::uint8_t>(0x80 | part));
      return;
    }
    out.push_back(part);
    --value;
  }
}

void appendLe32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<std::uint8_t>(value >> shift));
}

std::uint32_t readLe32(std::span<const std::uint8_t> bytes, std::size_t offset) {
  return static_cast<std::uint32_t>(bytes[offset]) | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

/** 读 BPS 的可变长整数；超出 end 或数值过大时抛出。 */
std::uint64_t readVarint(std::span<const std::uint8_t> patch, std::size_t& pos, std::size_t end) {
  std::uint64_t data = 0;
  std::uint64_t shift = 1;
  for (;;) {
    if (pos >= end) invalid("BPS 补丁的数据不完整");
    const std::uint8_t byte = patch[pos++];
    data += static_cast<std::uint64_t>(byte & 0x7F) * shift;
    if ((byte & 0x80) != 0) return data;
    shift <<= 7;
    if (shift > (std::uint64_t{1} << 56)) invalid("BPS 补丁里的数值过大");
    data += shift;
  }
}

void requireSameSize(std::span<const std::uint8_t> original, std::span<const std::uint8_t> modified) {
  if (original.size() != modified.size()) invalid("生成补丁要求原件与修改后大小相同");
}

std::vector<std::uint8_t> applyIps(std::span<const std::uint8_t> source, std::span<const std::uint8_t> patch) {
  std::vector<std::uint8_t> result(source.begin(), source.end());
  std::size_t pos = sizeof(IPS_HEADER) - 1;
  for (;;) {
    if (pos + 3 > patch.size()) invalid("IPS 补丁缺少结尾标记");
    if (std::equal(patch.begin() + static_cast<std::ptrdiff_t>(pos), patch.begin() + static_cast<std::ptrdiff_t>(pos + 3), IPS_FOOTER)) return result;
    if (pos + 5 > patch.size()) invalid("IPS 补丁的记录不完整");
    const std::size_t offset = (static_cast<std::size_t>(patch[pos]) << 16) | (static_cast<std::size_t>(patch[pos + 1]) << 8) | patch[pos + 2];
    std::size_t length = (static_cast<std::size_t>(patch[pos + 3]) << 8) | patch[pos + 4];
    pos += 5;
    if (length == 0) {
      if (pos + 3 > patch.size()) invalid("IPS 补丁的重复记录不完整");
      length = (static_cast<std::size_t>(patch[pos]) << 8) | patch[pos + 1];
      const std::uint8_t value = patch[pos + 2];
      pos += 3;
      if (offset > result.size() || length > result.size() - offset) invalid("IPS 补丁改动的范围超出文件，会改变文件大小");
      std::fill_n(result.begin() + static_cast<std::ptrdiff_t>(offset), length, value);
    } else {
      if (pos + length > patch.size()) invalid("IPS 补丁的记录不完整");
      if (offset > result.size() || length > result.size() - offset) invalid("IPS 补丁改动的范围超出文件，会改变文件大小");
      std::copy_n(patch.begin() + static_cast<std::ptrdiff_t>(pos), length, result.begin() + static_cast<std::ptrdiff_t>(offset));
      pos += length;
    }
  }
}

std::vector<std::uint8_t> applyBps(std::span<const std::uint8_t> source, std::span<const std::uint8_t> patch) {
  constexpr std::size_t FOOTER = 12;
  if (patch.size() < sizeof(BPS_HEADER) - 1 + 3 + FOOTER) invalid("BPS 补丁太短");
  const std::size_t end = patch.size() - FOOTER;
  if (shared::crc32(patch.first(patch.size() - 4)) != readLe32(patch, patch.size() - 4)) invalid("BPS 补丁自身的校验不符，文件已损坏");
  std::size_t pos = sizeof(BPS_HEADER) - 1;
  const std::uint64_t sourceSize = readVarint(patch, pos, end);
  const std::uint64_t targetSize = readVarint(patch, pos, end);
  const std::uint64_t metadataSize = readVarint(patch, pos, end);
  if (metadataSize > end - pos) invalid("BPS 补丁的附加信息不完整");
  pos += static_cast<std::size_t>(metadataSize);
  if (sourceSize != source.size()) invalid("这个 BPS 补丁是给大小为 " + std::to_string(sourceSize) + " 字节的文件做的，当前文件是 " + std::to_string(source.size()) + " 字节");
  if (targetSize != source.size()) invalid("这个 BPS 补丁会改变文件大小，不支持");
  if (shared::crc32(source) != readLe32(patch, patch.size() - 12)) invalid("当前内容与补丁要求的原文件不一致（校验不符）");

  std::vector<std::uint8_t> target(static_cast<std::size_t>(targetSize), 0);
  std::size_t outputOffset = 0;
  std::int64_t sourceRelative = 0;
  std::int64_t targetRelative = 0;
  while (pos < end) {
    const std::uint64_t command = readVarint(patch, pos, end);
    const std::size_t length = static_cast<std::size_t>(command >> 2) + 1;
    if (length > target.size() - outputOffset) invalid("BPS 补丁的写入超出文件范围");
    switch (command & 3) {
      case 0:
        std::copy_n(source.begin() + static_cast<std::ptrdiff_t>(outputOffset), length, target.begin() + static_cast<std::ptrdiff_t>(outputOffset));
        outputOffset += length;
        break;
      case 1:
        if (length > end - pos) invalid("BPS 补丁的数据不完整");
        std::copy_n(patch.begin() + static_cast<std::ptrdiff_t>(pos), length, target.begin() + static_cast<std::ptrdiff_t>(outputOffset));
        pos += length;
        outputOffset += length;
        break;
      default: {
        const std::uint64_t data = readVarint(patch, pos, end);
        const auto delta = static_cast<std::int64_t>(data >> 1);
        std::int64_t& relative = (command & 3) == 2 ? sourceRelative : targetRelative;
        relative += (data & 1) != 0 ? -delta : delta;
        if (relative < 0) invalid("BPS 补丁的复制位置越界");
        for (std::size_t index = 0; index < length; ++index) {
          const auto from = static_cast<std::size_t>(relative);
          if ((command & 3) == 2) {
            if (from >= source.size()) invalid("BPS 补丁的复制位置越界");
            target[outputOffset++] = source[from];
          } else {
            if (from >= outputOffset) invalid("BPS 补丁的复制位置越界");
            target[outputOffset++] = target[from];
          }
          ++relative;
        }
        break;
      }
    }
  }
  if (outputOffset != target.size()) invalid("BPS 补丁没有写满整个文件");
  if (shared::crc32(target) != readLe32(patch, patch.size() - 8)) invalid("应用补丁后的内容校验不符");
  return target;
}

}  // namespace

PatchFormat detectPatchFormat(std::span<const std::uint8_t> patch) {
  if (patch.size() >= sizeof(IPS_HEADER) - 1 && std::equal(IPS_HEADER, IPS_HEADER + sizeof(IPS_HEADER) - 1, patch.begin())) return PatchFormat::Ips;
  if (patch.size() >= sizeof(BPS_HEADER) - 1 && std::equal(BPS_HEADER, BPS_HEADER + sizeof(BPS_HEADER) - 1, patch.begin())) return PatchFormat::Bps;
  invalid("不是 IPS 或 BPS 补丁文件");
}

std::vector<std::uint8_t> createIps(std::span<const std::uint8_t> original, std::span<const std::uint8_t> modified) {
  requireSameSize(original, modified);
  const std::size_t size = original.size();
  if (size > IPS_LIMIT) invalid("文件超过 16 MiB，IPS 表示不了，请改用 BPS");
  std::vector<std::uint8_t> out;
  appendText(out, IPS_HEADER, sizeof(IPS_HEADER) - 1);
  std::size_t index = 0;
  while (index < size) {
    if (original[index] == modified[index]) {
      ++index;
      continue;
    }
    const std::size_t start = index;
    std::size_t end = index + 1;
    for (;;) {
      std::size_t probe = end;
      while (probe < size && probe - end < IPS_MERGE_GAP && original[probe] == modified[probe]) ++probe;
      if (probe < size && original[probe] != modified[probe]) {
        end = probe + 1;
      } else {
        break;
      }
    }
    for (std::size_t from = start; from < end;) {
      std::size_t begin = from;
      // 偏移恰好是 "EOF" 会被读成结尾，把这条记录提前一个字节开始
      if (begin == IPS_EOF_OFFSET) --begin;
      const std::size_t length = std::min(end - begin, IPS_MAX_RECORD);
      out.push_back(static_cast<std::uint8_t>(begin >> 16));
      out.push_back(static_cast<std::uint8_t>(begin >> 8));
      out.push_back(static_cast<std::uint8_t>(begin));
      out.push_back(static_cast<std::uint8_t>(length >> 8));
      out.push_back(static_cast<std::uint8_t>(length));
      out.insert(out.end(), modified.begin() + static_cast<std::ptrdiff_t>(begin), modified.begin() + static_cast<std::ptrdiff_t>(begin + length));
      from = begin + length;
    }
    index = end;
  }
  appendText(out, IPS_FOOTER, sizeof(IPS_FOOTER) - 1);
  return out;
}

std::vector<std::uint8_t> createBps(std::span<const std::uint8_t> original, std::span<const std::uint8_t> modified) {
  requireSameSize(original, modified);
  const std::size_t size = original.size();
  std::vector<std::uint8_t> out;
  appendText(out, BPS_HEADER, sizeof(BPS_HEADER) - 1);
  appendVarint(out, size);
  appendVarint(out, size);
  appendVarint(out, 0);
  std::size_t index = 0;
  while (index < size) {
    const bool same = original[index] == modified[index];
    std::size_t end = index + 1;
    while (end < size && (original[end] == modified[end]) == same) ++end;
    const std::size_t length = end - index;
    // 相同的一段用 SourceRead（0），不同的一段用 TargetRead（1）并带上新内容
    appendVarint(out, ((static_cast<std::uint64_t>(length) - 1) << 2) | (same ? 0U : 1U));
    if (!same) out.insert(out.end(), modified.begin() + static_cast<std::ptrdiff_t>(index), modified.begin() + static_cast<std::ptrdiff_t>(end));
    index = end;
  }
  appendLe32(out, shared::crc32(original));
  appendLe32(out, shared::crc32(modified));
  appendLe32(out, shared::crc32(out));
  return out;
}

std::vector<std::uint8_t> applyPatch(std::span<const std::uint8_t> source, std::span<const std::uint8_t> patch) {
  return detectPatchFormat(patch) == PatchFormat::Ips ? applyIps(source, patch) : applyBps(source, patch);
}

}  // namespace ember::logic::inspector
