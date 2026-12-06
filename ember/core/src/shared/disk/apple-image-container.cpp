/*
 * ------------------------------------------------------------------------
 * 名称：apple-image-container.cpp
 * 说明：苹果 5.25 英寸软盘镜像文件外壳与扇区顺序判定的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-05
 * 备注：无。
 * ------------------------------------------------------------------------
 */

#include "shared/disk/apple-image-container.hpp"

#include <array>
#include <cstring>

#include "shared/disk/apple-sector-order.hpp"

namespace ember::shared {

namespace {

constexpr std::size_t MAC_BINARY_HEADER_SIZE = 128;
/** MacBinary 头里数据分支长度（4 字节大端）的位置。 */
constexpr std::size_t MAC_BINARY_DATA_LENGTH = 83;
constexpr std::size_t IMG2_HEADER_SIZE = 64;
constexpr std::size_t IMG2_MAX_VERSION = 1;
constexpr std::uint32_t IMG2_FORMAT_DOS = 0;
constexpr std::uint32_t IMG2_FORMAT_PRODOS = 1;
constexpr std::uint32_t IMG2_FORMAT_NIBBLE = 2;
constexpr std::uint32_t IMG2_FLAG_LOCKED = 0x80000000U;
constexpr std::uint32_t IMG2_FLAG_VOLUME_VALID = 0x100U;
constexpr std::size_t PRODOS_BLOCK_BYTES = 512;
/** 35 道变体的大小范围与两个带附加字节的大小。 */
constexpr std::size_t VARIANT_MIN = 143105;
constexpr std::size_t VARIANT_MAX = 143364;
constexpr std::size_t VARIANT_WITH_43_BYTES = 143403;
constexpr std::size_t VARIANT_WITH_128_BYTES = 143488;
/** DOS 3.3 的目录在第 17 道，ProDOS 的卷目录从块 2 开始占 4 块。 */
constexpr unsigned CATALOG_TRACK = 17;
constexpr unsigned DIRECTORY_FIRST_BLOCK = 2;
constexpr unsigned DIRECTORY_BLOCKS = 4;

std::uint32_t readLe16(std::span<const std::uint8_t> bytes, std::size_t at) { return static_cast<std::uint32_t>(bytes[at] | (bytes[at + 1] << 8)); }

std::uint32_t readLe32(std::span<const std::uint8_t> bytes, std::size_t at) {
  return static_cast<std::uint32_t>(bytes[at]) | (static_cast<std::uint32_t>(bytes[at + 1]) << 8) | (static_cast<std::uint32_t>(bytes[at + 2]) << 16) | (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
}

std::uint32_t readBe32(std::span<const std::uint8_t> bytes, std::size_t at) {
  return (static_cast<std::uint32_t>(bytes[at]) << 24) | (static_cast<std::uint32_t>(bytes[at + 1]) << 16) | (static_cast<std::uint32_t>(bytes[at + 2]) << 8) | static_cast<std::uint32_t>(bytes[at + 3]);
}

/** MacBinary 头：第 0 字节为 0，文件名长度小于 120，名字之后的字节为 0，字节 $7A、$7B 都是 $81。 */
bool isMacBinary(std::span<const std::uint8_t> file) {
  return file.size() > MAC_BINARY_HEADER_SIZE && file[0] == 0 && file[1] < 120 && file[static_cast<std::size_t>(file[1]) + 2] == 0 && file[0x7A] == 0x81 && file[0x7B] == 0x81;
}

/** 认 2IMG 头：合格时更新数据的位置、大小与附带的信息；不合格时保持原样。 */
void applyImg2Header(std::span<const std::uint8_t> file, AppleContainer& box) {
  const std::span<const std::uint8_t> region = file.subspan(box.dataOffset, box.dataSize);
  if (region.size() < IMG2_HEADER_SIZE || std::memcmp(region.data(), "2IMG", 4) != 0) return;
  if (readLe16(region, 8) != IMG2_HEADER_SIZE || readLe16(region, 10) > IMG2_MAX_VERSION) return;
  const std::uint32_t format = readLe32(region, 12);
  const std::uint32_t flags = readLe32(region, 16);
  const std::uint64_t blocks = readLe32(region, 20);
  const std::uint32_t declaredOffset = readLe32(region, 24);
  const std::uint32_t length = readLe32(region, 28);
  const std::size_t start = declaredOffset >= IMG2_HEADER_SIZE && declaredOffset <= region.size() ? declaredOffset : IMG2_HEADER_SIZE;
  // 数据长度为 0 时 ProDOS 盘按块数算大小
  const std::uint64_t size = length != 0 ? length : (format == IMG2_FORMAT_PRODOS ? blocks * PRODOS_BLOCK_BYTES : 0);
  if (size == 0 || size > region.size() - start) return;
  AppleDeclaredFormat declared = AppleDeclaredFormat::None;
  if (format == IMG2_FORMAT_DOS && size >= APPLE_STANDARD_TRACKS * APPLE_TRACK_BYTES) declared = AppleDeclaredFormat::DosOrder;
  else if (format == IMG2_FORMAT_PRODOS && size >= APPLE_STANDARD_TRACKS * APPLE_TRACK_BYTES && size <= APPLE_MAX_TRACKS * APPLE_TRACK_BYTES) declared = AppleDeclaredFormat::ProDosOrder;
  else if (format == IMG2_FORMAT_NIBBLE && size == APPLE_STANDARD_TRACKS * APPLE_NIBBLE_TRACK_BYTES) declared = AppleDeclaredFormat::Nibble;
  if (declared == AppleDeclaredFormat::None) return;
  box.declared = declared;
  box.dataOffset += start;
  box.dataSize = static_cast<std::size_t>(size);
  box.locked = (flags & IMG2_FLAG_LOCKED) != 0;
  if (declared == AppleDeclaredFormat::DosOrder && (flags & IMG2_FLAG_VOLUME_VALID) != 0) box.volume = static_cast<std::uint8_t>(flags & 0xFFU);
}

/** 第 track 道、文件顺序为 fileOrder 的镜像里，ProDOS 逻辑扇区 logical 的偏移。 */
std::size_t proDosSectorOffset(AppleSectorOrder fileOrder, unsigned track, unsigned logical) {
  const auto& inverse = fileOrder == AppleSectorOrder::Dos ? APPLE_DOS_INVERSE : APPLE_PRODOS_INVERSE;
  return (static_cast<std::size_t>(track) * APPLE_SECTORS_PER_TRACK + inverse[APPLE_PRODOS_ORDER[logical]]) * 256;
}

/** 同上，DOS 逻辑扇区。 */
std::size_t dosSectorOffset(AppleSectorOrder fileOrder, unsigned track, unsigned logical) {
  const auto& inverse = fileOrder == AppleSectorOrder::Dos ? APPLE_DOS_INVERSE : APPLE_PRODOS_INVERSE;
  return (static_cast<std::size_t>(track) * APPLE_SECTORS_PER_TRACK + inverse[APPLE_DOS_ORDER[logical]]) * 256;
}

/** DOS 3.3 的目录扇区 15 到 1 依次链接：扇区 s 的第 2 字节（下一个目录扇区号）是 s - 1。 */
bool dosCatalogChained(std::span<const std::uint8_t> data, AppleSectorOrder fileOrder) {
  for (unsigned sector = 1; sector < APPLE_SECTORS_PER_TRACK; ++sector) {
    if (data[dosSectorOffset(fileOrder, CATALOG_TRACK, sector) + 2] != sector - 1) return false;
  }
  return true;
}

/** ProDOS 的卷目录块 2 到 5 依次相连：前一块号与后一块号（0 表示没有）。 */
bool proDosDirectoryChained(std::span<const std::uint8_t> data, AppleSectorOrder fileOrder) {
  for (unsigned index = 0; index < DIRECTORY_BLOCKS; ++index) {
    const unsigned block = DIRECTORY_FIRST_BLOCK + index;
    const std::size_t at = proDosSectorOffset(fileOrder, block / 8, 2 * (block % 8));
    const unsigned previous = index == 0 ? 0 : block - 1;
    const unsigned next = index + 1 == DIRECTORY_BLOCKS ? 0 : block + 1;
    if (readLe16(data, at) != previous || readLe16(data, at + 2) != next) return false;
  }
  return true;
}

}  // namespace

AppleContainer parseAppleContainer(std::span<const std::uint8_t> file) {
  AppleContainer box;
  box.dataSize = file.size();
  if (isMacBinary(file)) {
    const std::size_t remaining = file.size() - MAC_BINARY_HEADER_SIZE;
    const std::uint32_t forkLength = readBe32(file, MAC_BINARY_DATA_LENGTH);
    box.dataOffset = MAC_BINARY_HEADER_SIZE;
    box.dataSize = forkLength != 0 && forkLength <= remaining ? forkLength : remaining;
  }
  applyImg2Header(file, box);
  return box;
}

unsigned appleSectorTrackCount(std::size_t dataSize) {
  if (dataSize > APPLE_MAX_TRACKS * APPLE_TRACK_BYTES) return 0;
  const bool wholeTracks = dataSize >= (APPLE_STANDARD_TRACKS + 1) * APPLE_TRACK_BYTES && dataSize % APPLE_TRACK_BYTES == 0;
  const bool variant = (dataSize >= VARIANT_MIN && dataSize <= VARIANT_MAX) || dataSize == VARIANT_WITH_43_BYTES || dataSize == VARIANT_WITH_128_BYTES;
  return wholeTracks || variant ? static_cast<unsigned>(dataSize / APPLE_TRACK_BYTES) : 0;
}

AppleSectorOrder detectAppleSectorOrder(std::span<const std::uint8_t> data) {
  if (data.size() < (CATALOG_TRACK + 1) * APPLE_TRACK_BYTES) return AppleSectorOrder::Unknown;
  for (const AppleSectorOrder order : {AppleSectorOrder::Dos, AppleSectorOrder::ProDos}) {
    if (dosCatalogChained(data, order) || proDosDirectoryChained(data, order)) return order;
  }
  return AppleSectorOrder::Unknown;
}

}  // namespace ember::shared
