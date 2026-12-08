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

/** Apple CP/M 的目录在第 3 道（块 0 与块 1，共 16 条 128 字节的记录，64 个目录项）；数据块号是 1 字节，块大小 1024 字节。 */
constexpr unsigned CPM_RESERVED_TRACKS = 3;
constexpr unsigned CPM_BLOCKS_PER_TRACK = 4;
constexpr std::size_t CPM_RECORD_SIZE = 128;
constexpr std::size_t CPM_ENTRY_SIZE = 32;

/** CP/M 的记录在镜像文件里的偏移：第 n 个逻辑扇区的物理扇区是 (3 × n) 除以 16 的余数，每个扇区放两条记录。 */
std::size_t cpmRecordOffset(unsigned track, unsigned record, AppleOrder fileOrder) {
  const unsigned physical = ((record >> 1) * 3U) % APPLE_SECTORS;
  const unsigned fileSector = inverseTable(fileOrder)[physical];
  return (static_cast<std::size_t>(track) * APPLE_SECTORS + fileSector) * APPLE_SECTOR_SIZE + (record & 1U) * CPM_RECORD_SIZE;
}

/** CP/M 目录里的文件名字节（去掉属性位后）是否可以显示：不能是控制字符。 */
bool cpmNameByteOk(std::uint8_t byte) {
  const std::uint8_t c = byte & 0x7FU;
  return c >= 0x20 && c <= 0x7E;
}

/** Apple CP/M 用户号 0x1F 的目录项是系统区的占位（如“cp/m sys”、“DOS 3.3”），不是文件。 */
constexpr std::uint8_t CPM_RESERVED_USER = 0x1F;

/**
 * Apple CP/M 的目录：64 个目录项里每一项都要合法——空项的第一个字节是 0xE5，用过的项用户号不超过 15（或是系统区占位的 0x1F，占位项不再检查其余字段）、
 * 文件名字节都可显示、范围号与记录数不超过上限、块号在盘片范围内；
 * 至少有一个用过的项，或者 64 项整个都是 0xE5（格式化后的空盘）。道数就是容器的道数（CP/M 盘上没有记载）。
 */
bool cpmDirectoryOk(std::span<const std::uint8_t> image, AppleOrder fileOrder, unsigned containerTracks) {
  if (containerTracks <= CPM_RESERVED_TRACKS) return false;
  const unsigned totalBlocks = (containerTracks - CPM_RESERVED_TRACKS) * CPM_BLOCKS_PER_TRACK;
  bool anyUsed = false;
  bool allFree = true;
  for (unsigned record = 0; record < 16; ++record) {
    const std::uint8_t* base = image.data() + cpmRecordOffset(CPM_RESERVED_TRACKS, record, fileOrder);
    for (std::size_t offset = 0; offset < CPM_RECORD_SIZE; offset += CPM_ENTRY_SIZE) {
      const std::uint8_t* entry = base + offset;
      if (entry[0] == 0xE5) {
        if (!std::all_of(entry, entry + CPM_ENTRY_SIZE, [](std::uint8_t byte) { return byte == 0xE5; })) allFree = false;
        continue;
      }
      allFree = false;
      // 系统区占位项的块号指向系统磁道（如 0x80 起），不在数据块范围里，不再检查
      if (entry[0] == CPM_RESERVED_USER) continue;
      if (entry[0] > 15 || entry[12] > 31 || entry[15] > 128) return false;
      for (std::size_t i = 1; i < 12; ++i) {
        if (!cpmNameByteOk(entry[i])) return false;
      }
      for (std::size_t i = 16; i < 32; ++i) {
        if (entry[i] >= totalBlocks) return false;
      }
      anyUsed = true;
    }
  }
  return anyUsed || allFree;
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
  // CP/M 盘上没有卷目录表，要等其他格式都排除之后再按目录项认
  for (const AppleOrder order : {preferred, other}) {
    if (cpmDirectoryOk(image, order, containerTracks)) return AppleIdentity{AppleKind::CpM, order, containerTracks, box.dataOffset};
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
