/*
 * ------------------------------------------------------------------------
 * 名称：apple-image.cpp
 * 说明：苹果软盘镜像的扇区顺序换算与文件系统识别（DOS 3.3、DOS 3.2、ProDOS、Apple Pascal）的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：无。
 * ------------------------------------------------------------------------
 */

#include "logic/filemanager/apple-image.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>

#include "logic/filemanager/disk-text.hpp"
#include "shared/disk/apple-image-container.hpp"
#include "shared/disk/apple-sector-order.hpp"

namespace ember::logic::filemanager {

namespace {

/** DOS 3.2 的镜像：35 道、每道 13 个扇区。 */
constexpr std::size_t IMAGE_SIZE_DOS32 = 35 * APPLE_SECTORS_13 * APPLE_SECTOR_SIZE;
/** DOS 卷目录表在第 17 道第 0 扇区。 */
constexpr unsigned VTOC_TRACK = 17;
/** ProDOS 的卷目录头在块 2。 */
constexpr unsigned PRODOS_KEY_BLOCK = 2;
constexpr std::size_t PRODOS_BLOCK_SIZE = 512;

using Table = std::array<std::uint8_t, shared::APPLE_SECTORS_PER_TRACK>;

const Table& orderTable(AppleOrder order) { return order == AppleOrder::Dos ? shared::APPLE_DOS_ORDER : shared::APPLE_PRODOS_ORDER; }
const Table& inverseTable(AppleOrder order) { return order == AppleOrder::Dos ? shared::APPLE_DOS_INVERSE : shared::APPLE_PRODOS_INVERSE; }

/** 文件系统顺序里第 track 道第 k 个扇区在镜像文件里的偏移。 */
std::size_t imageOffset(unsigned track, unsigned k, AppleOrder fileOrder, AppleOrder fsOrder) {
  const unsigned physical = orderTable(fsOrder)[k];
  const unsigned fileSector = inverseTable(fileOrder)[physical];
  return (static_cast<std::size_t>(track) * APPLE_SECTORS + fileSector) * APPLE_SECTOR_SIZE;
}

/** DOS 3.3 的卷目录表；tracks 给出盘真实的磁道数（35 道的盘可以存放在 40 道的镜像容器里，多出的道不属于文件系统）。 */
bool dosVtocOk(std::span<const std::uint8_t> image, AppleOrder fileOrder, unsigned containerTracks, unsigned& tracks) {
  const std::uint8_t* sector = image.data() + imageOffset(VTOC_TRACK, 0, fileOrder, AppleOrder::Dos);
  if (sector[1] != VTOC_TRACK || sector[0x27] != 122 || sector[0x35] != APPLE_SECTORS) return false;
  const unsigned declared = sector[0x34];
  if (declared <= VTOC_TRACK || declared > containerTracks) return false;
  tracks = declared;
  return true;
}

/** ProDOS 的卷目录头；tracks 按总块数换算（每道 8 块），不超过容器的道数。 */
bool proDosHeaderOk(std::span<const std::uint8_t> image, AppleOrder fileOrder, unsigned containerTracks, unsigned& tracks) {
  std::array<std::uint8_t, PRODOS_BLOCK_SIZE> block{};
  const unsigned track = PRODOS_KEY_BLOCK / 8;
  const unsigned first = 2 * (PRODOS_KEY_BLOCK % 8);
  const std::uint8_t* low = image.data() + imageOffset(track, first, fileOrder, AppleOrder::ProDos);
  const std::uint8_t* high = image.data() + imageOffset(track, first + 1, fileOrder, AppleOrder::ProDos);
  std::copy(low, low + APPLE_SECTOR_SIZE, block.begin());
  std::copy(high, high + APPLE_SECTOR_SIZE, block.begin() + APPLE_SECTOR_SIZE);
  const unsigned nameLength = block[4] & 0x0FU;
  const std::uint32_t totalBlocks = readLe16(block.data() + 0x29);
  if (!(block[0] == 0 && block[1] == 0 && readLe16(block.data() + 2) == PRODOS_KEY_BLOCK + 1 && (block[4] >> 4) == 0xF && nameLength >= 1 && block[0x23] == 0x27 && block[0x24] == 0x0D &&
        totalBlocks >= 1 && totalBlocks <= containerTracks * 8))
    return false;
  tracks = (totalBlocks + 7) / 8;
  return true;
}

/** Apple Pascal 的卷目录头：也在块 2（Pascal 与 ProDOS 的块排列相同）；卷头 22 字节，后面是 26 字节一项的目录，目录占块 2 到 5。 */
bool pascalHeaderOk(std::span<const std::uint8_t> image, AppleOrder fileOrder, unsigned containerTracks, unsigned& tracks) {
  std::array<std::uint8_t, PRODOS_BLOCK_SIZE> block{};
  const unsigned track = PRODOS_KEY_BLOCK / 8;
  const unsigned first = 2 * (PRODOS_KEY_BLOCK % 8);
  const std::uint8_t* low = image.data() + imageOffset(track, first, fileOrder, AppleOrder::ProDos);
  const std::uint8_t* high = image.data() + imageOffset(track, first + 1, fileOrder, AppleOrder::ProDos);
  std::copy(low, low + APPLE_SECTOR_SIZE, block.begin());
  std::copy(high, high + APPLE_SECTOR_SIZE, block.begin() + APPLE_SECTOR_SIZE);
  if (readLe16(block.data()) != 0 || readLe16(block.data() + 2) != 6 || readLe16(block.data() + 4) != 0) return false;
  const unsigned nameLength = block[6];
  const std::uint32_t totalBlocks = readLe16(block.data() + 0x0E);
  const std::uint32_t fileCount = readLe16(block.data() + 0x10);
  if (nameLength < 1 || nameLength > 7 || fileCount > 77 || totalBlocks < 1 || totalBlocks > containerTracks * 8) return false;
  for (unsigned i = 0; i < nameLength; ++i) {
    const std::uint8_t byte = block[7 + i];
    if (byte < 0x20 || byte > 0x7E) return false;
  }
  tracks = (totalBlocks + 7) / 8;
  return true;
}

}  // namespace

AppleIdentity identifyApple(const std::vector<std::uint8_t>& file, std::string_view extension) {
  // 去掉 MacBinary 头与 2IMG 头，只看盘片数据
  const shared::AppleContainer box = shared::parseAppleContainer(file);
  const std::span<const std::uint8_t> image = std::span<const std::uint8_t>(file).subspan(box.dataOffset, box.dataSize);
  // DOS 3.2：镜像按物理扇区号排列，卷目录表的目录起始磁道是 17、每扇区 122 对磁道扇区、每道 13 个扇区。
  if (image.size() == IMAGE_SIZE_DOS32) {
    const std::uint8_t* sector = image.data() + static_cast<std::size_t>(VTOC_TRACK) * APPLE_SECTORS_13 * APPLE_SECTOR_SIZE;
    const unsigned declared = sector[0x34];
    if (sector[1] == VTOC_TRACK && sector[0x27] == 122 && sector[0x35] == APPLE_SECTORS_13 && declared > VTOC_TRACK && declared <= 35) {
      return AppleIdentity{AppleKind::Dos32, AppleOrder::Dos, declared, box.dataOffset};
    }
    return {};
  }
  const unsigned containerTracks = shared::appleSectorTrackCount(image.size());
  if (containerTracks == 0) return {};
  // 扇区顺序：2IMG 头声明了就照它，否则按第 17 道的目录链接认（DOS 3.3 的盘存成 ProDOS 顺序时，
  // 卷目录表在两种顺序下位置相同，靠它分不出顺序），认不出时按扩展名偏好
  AppleOrder preferred = extension == "po" ? AppleOrder::ProDos : AppleOrder::Dos;
  if (box.declared == shared::AppleDeclaredFormat::DosOrder) {
    preferred = AppleOrder::Dos;
  } else if (box.declared == shared::AppleDeclaredFormat::ProDosOrder) {
    preferred = AppleOrder::ProDos;
  } else {
    const shared::AppleSectorOrder detected = shared::detectAppleSectorOrder(image);
    if (detected == shared::AppleSectorOrder::Dos) preferred = AppleOrder::Dos;
    else if (detected == shared::AppleSectorOrder::ProDos) preferred = AppleOrder::ProDos;
  }
  const AppleOrder other = preferred == AppleOrder::Dos ? AppleOrder::ProDos : AppleOrder::Dos;
  for (const AppleOrder order : {preferred, other}) {
    unsigned tracks = 0;
    if (proDosHeaderOk(image, order, containerTracks, tracks)) return AppleIdentity{AppleKind::ProDos, order, tracks, box.dataOffset};
    if (dosVtocOk(image, order, containerTracks, tracks)) return AppleIdentity{AppleKind::Dos33, order, tracks, box.dataOffset};
    if (pascalHeaderOk(image, order, containerTracks, tracks)) return AppleIdentity{AppleKind::Pascal, order, tracks, box.dataOffset};
  }
  return {};
}

std::vector<std::uint8_t> appleToLinear(const std::vector<std::uint8_t>& image, AppleOrder fileOrder, AppleOrder fsOrder, unsigned tracks, std::size_t sectorsPerTrack, std::size_t dataOffset) {
  std::vector<std::uint8_t> linear(static_cast<std::size_t>(tracks) * sectorsPerTrack * APPLE_SECTOR_SIZE);
  const auto base = image.begin() + static_cast<std::ptrdiff_t>(dataOffset);
  // DOS 3.2：镜像按物理扇区号排列，逻辑号与物理号相同，直接拷。
  if (sectorsPerTrack == APPLE_SECTORS_13) {
    std::copy_n(base, static_cast<std::ptrdiff_t>(linear.size()), linear.begin());
    return linear;
  }
  for (unsigned track = 0; track < tracks; ++track) {
    for (unsigned k = 0; k < APPLE_SECTORS; ++k) {
      const auto begin = base + static_cast<std::ptrdiff_t>(imageOffset(track, k, fileOrder, fsOrder));
      std::copy(begin, begin + static_cast<std::ptrdiff_t>(APPLE_SECTOR_SIZE), linear.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(track) * APPLE_SECTORS + k) * APPLE_SECTOR_SIZE));
    }
  }
  return linear;
}

void appleFromLinear(std::vector<std::uint8_t>& image, const std::vector<std::uint8_t>& linear, AppleOrder fileOrder, AppleOrder fsOrder, unsigned tracks, std::size_t sectorsPerTrack, std::size_t dataOffset) {
  const auto base = image.begin() + static_cast<std::ptrdiff_t>(dataOffset);
  if (sectorsPerTrack == APPLE_SECTORS_13) {
    std::copy_n(linear.begin(), static_cast<std::ptrdiff_t>(std::min(linear.size(), image.size() - dataOffset)), base);
    return;
  }
  for (unsigned track = 0; track < tracks; ++track) {
    for (unsigned k = 0; k < APPLE_SECTORS; ++k) {
      const auto begin = linear.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(track) * APPLE_SECTORS + k) * APPLE_SECTOR_SIZE);
      std::copy(begin, begin + static_cast<std::ptrdiff_t>(APPLE_SECTOR_SIZE), base + static_cast<std::ptrdiff_t>(imageOffset(track, k, fileOrder, fsOrder)));
    }
  }
}

}  // namespace ember::logic::filemanager
