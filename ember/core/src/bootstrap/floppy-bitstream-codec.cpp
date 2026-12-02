/*
 * ------------------------------------------------------------------------
 * 名称：floppy-bitstream-codec.cpp
 * 说明：位流格式软盘镜像的编解码器的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：无。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/floppy-bitstream-codec.hpp"

#include <algorithm>

#include "logic/hardware/disk2/disk2-codec.hpp"

namespace ember::bootstrap {

namespace {

namespace disk2 = logic::hardware::disk2;

/** WOZ 磁道表里整数磁道对应的四分之一磁道下标倍数。 */
constexpr std::size_t QUARTER_TRACKS_PER_TRACK = 4;
/** 35 道盘与 40 道盘。 */
constexpr unsigned STANDARD_TRACKS = 35;
constexpr unsigned EXTENDED_TRACKS = 40;
/** 金字塔的盘每道 14 个扇区，扇区号从 0 到 13。 */
constexpr unsigned PYRAMID_SECTORS_PER_TRACK = 14;

/** 把镜像拆成每个磁道一圈位（每个元素是 0 或 1）；大小或格式不对时为空。 */
std::optional<std::vector<std::vector<std::uint8_t>>> readTrackBits(std::span<const std::uint8_t> image, std::string_view extension) {
  unsigned tracks = 0;
  std::vector<std::vector<std::uint8_t>> trackBits;
  if (extension == "nib") {
    if (image.size() == STANDARD_TRACKS * disk2::NIBBLE_TRACK_BYTES) tracks = STANDARD_TRACKS;
    else if (image.size() == EXTENDED_TRACKS * disk2::NIBBLE_TRACK_BYTES) tracks = EXTENDED_TRACKS;
    else return std::nullopt;
    for (unsigned track = 0; track < tracks; ++track) trackBits.push_back(disk2::nibblesToBits(image.subspan(static_cast<std::size_t>(track) * disk2::NIBBLE_TRACK_BYTES, disk2::NIBBLE_TRACK_BYTES)));
  } else if (extension == "woz") {
    const std::optional<disk2::WozImage> woz = disk2::parseWoz(image);
    if (!woz) return std::nullopt;
    tracks = STANDARD_TRACKS;
    trackBits.resize(EXTENDED_TRACKS);
    for (unsigned track = 0; track < EXTENDED_TRACKS; ++track) {
      const std::int16_t index = woz->trackMap[track * QUARTER_TRACKS_PER_TRACK];
      if (index < 0) continue;
      trackBits[track] = disk2::wozTrackBits(image, woz->tracks[static_cast<std::size_t>(index)]);
      if (track >= STANDARD_TRACKS) tracks = EXTENDED_TRACKS;
    }
    trackBits.resize(tracks);
  } else {
    return std::nullopt;
  }
  return trackBits;
}

}  // namespace

std::optional<std::vector<std::uint8_t>> FloppyBitstreamCodec::decode(std::span<const std::uint8_t> image, std::string_view extension) const {
  const std::optional<std::vector<std::vector<std::uint8_t>>> trackBits = readTrackBits(image, extension);
  if (!trackBits) return std::nullopt;
  const auto tracks = static_cast<unsigned>(trackBits->size());
  const disk2::Format format = disk2::appleDosFormat(tracks);
  // 13 扇区的盘（DOS 3.2，5 加 3 编码）：任何磁道都解不出 16 扇区的地址场时按 13 扇区解，
  // 镜像按物理扇区号排列（每道 13 个扇区）。
  bool any16 = false;
  for (const std::vector<std::uint8_t>& bits : *trackBits) {
    if (!disk2::decodeTrack(format, bits).empty()) {
      any16 = true;
      break;
    }
  }
  if (!any16) {
    const disk2::Format format13 = disk2::appleDos32Format();
    std::vector<std::uint8_t> result13(static_cast<std::size_t>(tracks) * format13.sectorsPerTrack * disk2::SECTOR_SIZE, 0);
    bool found = false;
    for (unsigned track = 0; track < tracks; ++track) {
      for (const disk2::DecodedSector& sector : disk2::decodeTrack(format13, (*trackBits)[track])) {
        if (sector.physical >= format13.sectorsPerTrack) continue;
        std::copy(sector.data.begin(), sector.data.end(), result13.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(track) * format13.sectorsPerTrack + sector.physical) * disk2::SECTOR_SIZE));
        found = true;
      }
    }
    if (found) return result13;
  }
  std::vector<std::uint8_t> result(static_cast<std::size_t>(tracks) * disk2::MAX_SECTORS_PER_TRACK * disk2::SECTOR_SIZE, 0);
  for (unsigned track = 0; track < tracks; ++track) {
    for (const disk2::DecodedSector& sector : disk2::decodeTrack(format, (*trackBits)[track])) {
      if (sector.logical >= disk2::MAX_SECTORS_PER_TRACK) continue;
      std::copy(sector.data.begin(), sector.data.end(), result.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(track) * disk2::MAX_SECTORS_PER_TRACK + sector.logical) * disk2::SECTOR_SIZE));
    }
  }
  return result;
}

std::optional<std::vector<std::uint8_t>> FloppyBitstreamCodec::decodePyramid(std::span<const std::uint8_t> image, std::string_view extension) const {
  const std::optional<std::vector<std::vector<std::uint8_t>>> trackBits = readTrackBits(image, extension);
  if (!trackBits || trackBits->size() != disk2::PYRAMID_FORMAT.trackCount) return std::nullopt;
  const auto tracks = static_cast<unsigned>(trackBits->size());
  std::vector<std::uint8_t> result(static_cast<std::size_t>(tracks) * disk2::PYRAMID_FORMAT.trackBytes(), 0);
  for (unsigned track = 0; track < tracks; ++track) {
    for (const disk2::DecodedSector& sector : disk2::decodeTrack(disk2::PYRAMID_FORMAT, (*trackBits)[track])) {
      if (sector.logical >= disk2::PYRAMID_FORMAT.sectorsPerTrack) continue;
      std::copy(sector.data.begin(), sector.data.end(),
                result.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(track) * disk2::PYRAMID_FORMAT.sectorsPerTrack + sector.logical) * disk2::SECTOR_SIZE));
    }
  }
  return result;
}

bool FloppyBitstreamCodec::isPyramidDisk(std::span<const std::uint8_t> image, std::string_view extension) const {
  const std::optional<std::vector<std::vector<std::uint8_t>>> trackBits = readTrackBits(image, extension);
  if (!trackBits) return false;
  // 金字塔的盘只有 40 道；35 道的苹果盘（含 13 扇区的 DOS 3.2）不按金字塔认，
  // 免得它的磁道碰巧解出扇区号小于 14 的假扇区时被误判。
  if (trackBits->size() != disk2::PYRAMID_FORMAT.trackCount) return false;
  // 按苹果的 16 个扇区解：金字塔的盘只出现 0 到 13 号扇区，出现 14、15 号扇区就是苹果的盘
  const disk2::Format format = disk2::appleDosFormat(static_cast<unsigned>(trackBits->size()));
  bool found = false;
  for (const std::vector<std::uint8_t>& bits : *trackBits) {
    for (const disk2::DecodedSector& sector : disk2::decodeTrack(format, bits)) {
      if (sector.physical >= PYRAMID_SECTORS_PER_TRACK) return false;
      found = true;
    }
  }
  return found;
}

std::optional<std::vector<std::uint8_t>> FloppyBitstreamCodec::encodePyramidNib(std::span<const std::uint8_t> image) const {
  if (image.size() != disk2::PYRAMID_FORMAT.imageSize()) return std::nullopt;
  std::vector<std::uint8_t> result;
  result.reserve(disk2::PYRAMID_FORMAT.trackCount * disk2::NIBBLE_TRACK_BYTES);
  for (unsigned track = 0; track < disk2::PYRAMID_FORMAT.trackCount; ++track) {
    const std::vector<std::uint8_t> bits = disk2::encodeTrack(disk2::PYRAMID_FORMAT, track, image.subspan(static_cast<std::size_t>(track) * disk2::PYRAMID_FORMAT.trackBytes(), disk2::PYRAMID_FORMAT.trackBytes()));
    const std::vector<std::uint8_t> nibbles = disk2::bitsToNibbles(bits);
    result.insert(result.end(), nibbles.begin(), nibbles.end());
    // 一圈不满 6656 个半字节时用同步字节补齐
    result.resize(result.size() + (disk2::NIBBLE_TRACK_BYTES > nibbles.size() ? disk2::NIBBLE_TRACK_BYTES - nibbles.size() : 0), 0xFF);
  }
  return result;
}

}  // namespace ember::bootstrap
