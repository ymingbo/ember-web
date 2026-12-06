/*
 * ------------------------------------------------------------------------
 * 名称：disk2-codec.hpp
 * 说明：5.25 英寸软盘的磁道编码：按盘片格式把一个磁道的扇区编成一圈磁盘上的位序列，
 *       或反过来从位序列里解出扇区；并按镜像的大小与内容认出盘片格式。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：半字节编码有两种：6 加 2（金字塔与苹果 16 扇区盘）与 5 加 3（苹果 13 扇区盘）。
 *       6 加 2：地址场 D5 AA 96、卷号、磁道、扇区、校验（各按 4 加 4 编码）、收尾 DE AA EB；
 *       数据场 D5 AA AD、343 个半字节（86 个辅助、256 个主体、1 个校验）、收尾 DE AA EB；
 *       5 加 3：地址场 D5 AA B5（其余同 6 加 2）；数据场 D5 AA AD、411 个 5 位半字节：
 *       每个字节拆成高 5 位与低 3 位，每 5 个字节一组，高 5 位直接存，低 3 位拼成三个 5 位值；
 *       先存第 256 个字节的低 3 位，再倒序存 153 个拼接值，再存 255 个高 5 位值与第 256 个字节的高 5 位，
 *       最后一个校验半字节；相邻半字节按异或链接；
 *       磁盘上存的是位：一个半字节是 8 位，最高位是 1；同步字节 FF 后面跟两个 0 位（共 10 位），
 *       读出时 0 位被跳过，只出现 FF；
 *       格式（Format）给出每道扇区数、磁道数、逻辑扇区号与物理扇区号的对应表、卷号、
 *       一圈的位数、各段同步字节的个数与半字节编码；
 *       镜像里的扇区按“逻辑扇区号”排列（偏移 = (磁道 × 每道扇区数 + 逻辑扇区) × 256），
 *       磁盘上的扇区号是物理扇区号；
 *       已有三种格式族：金字塔 PEC-9588 的磁盘操作系统（每道 14 个扇区、40 道，
 *       对应表是 ROM 里 $BEB8 的交错表）、
 *       苹果 DOS 3.3 与 ProDOS 的磁盘（每道 16 个扇区、35 到 40 道，.dsk 按 DOS 顺序、
 *       .po 按 ProDOS 顺序排扇区，两种顺序由镜像内容认出，镜像文件可以带 MacBinary 头或 2IMG 头）、
 *       苹果 DOS 3.2 的磁盘（每道 13 个扇区、35 道，镜像按物理扇区号排列，5 加 3 编码）；
 *       另有两种按磁道存放位序列的镜像：.nib 是 35 或 40 个磁道，每道 6656 个半字节（每个半字节
 *       8 位，同步字节只有 FF，没有多出来的 0 位；金字塔只认 40 个磁道的），
 *       .woz 是带磁道表的位序列文件（WOZ1 与 WOZ2，只支持 5.25 英寸），读头位置按四分之一磁道查表。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "shared/disk/apple-sector-order.hpp"

namespace ember::logic::hardware::disk2 {

/** 读头能走到的最大磁道数，也是磁道缓存的个数（任何格式的磁道数都不超过它）。 */
inline constexpr unsigned TRACK_COUNT = 40;
/** 扇区大小（字节）。 */
inline constexpr std::size_t SECTOR_SIZE = 256;
/** 每道扇区数的上限。 */
inline constexpr unsigned MAX_SECTORS_PER_TRACK = 16;
/** .nib 镜像一个磁道的字节数。 */
inline constexpr std::size_t NIBBLE_TRACK_BYTES = 6656;

/** 镜像里磁道的存放方式。 */
enum class Layout : std::uint8_t {
  /** 按扇区存放，磁道由编码器编出。 */
  sector,
  /** .nib：每个磁道直接存半字节。 */
  nibble,
  /** .woz：带磁道表的位序列。 */
  woz,
};

/** 数据场的半字节编码。 */
enum class Encoding : std::uint8_t {
  /** 6 加 2：每半字节 6 位，地址场 D5 AA 96。 */
  sixAndTwo,
  /** 5 加 3：每半字节 5 位，地址场 D5 AA B5（苹果 13 扇区盘）。 */
  fiveAndThree,
};

/** 一种盘片格式。 */
struct Format {
  /** 镜像里的磁道数。 */
  unsigned trackCount{0};
  /** 每道扇区数。 */
  unsigned sectorsPerTrack{0};
  /** 逻辑扇区号换成物理扇区号的对应表（前 sectorsPerTrack 项有效）。 */
  std::array<std::uint8_t, MAX_SECTORS_PER_TRACK> logicalToPhysical{};
  /** 地址场里的卷号。 */
  std::uint8_t volume{254};
  /** 一圈的位数。 */
  std::size_t trackBits{50000};
  /** 磁道开头的同步字节个数。 */
  std::size_t gapTrackStart{128};
  /** 地址场与数据场之间的同步字节个数。 */
  std::size_t gapAfterAddress{6};
  /**
   * 每个扇区后面的同步字节个数：要留够，学习机重写一个扇区时写得比原来慢，不能压到下一个地址场。
   */
  std::size_t gapAfterData{50};
  /** 磁道的存放方式。 */
  Layout layout{Layout::sector};
  /** 数据场的半字节编码（只对按扇区存放的镜像有意义）。 */
  Encoding encoding{Encoding::sixAndTwo};
  /**
   * 读写是否用位级时序模型：苹果机的 RWTS 每次读写消费一个整半字节，用半字节索引模型（默认 false）；
   * 金字塔学习机的 RWTS 靠锁存保持逐位读，要用位级模型（true）。.woz 不论此标志都用位级。
   */
  bool bitRead{false};
  /** 盘片数据在镜像文件里的起始偏移（MacBinary 头、2IMG 头之后），以下的偏移都从这里算起。 */
  std::size_t dataOffset{0};
  /** 盘片被头里的标志锁定：按写保护处理。 */
  bool locked{false};

  /** 一个磁道在镜像里的字节数。 */
  [[nodiscard]] constexpr std::size_t trackBytes() const { return sectorsPerTrack * SECTOR_SIZE; }
  /** 镜像的大小（字节）。 */
  [[nodiscard]] constexpr std::size_t imageSize() const { return trackCount * trackBytes(); }
};

/** 金字塔 PEC-9588 的盘片格式：40 道、每道 14 个扇区，镜像 143360 字节。 */
inline constexpr Format PYRAMID_FORMAT{40, 14, {0, 11, 9, 7, 5, 3, 1, 12, 10, 8, 6, 4, 2, 13, 0, 0}, 254, 50000, 128, 6, 50};

/**
 * 苹果 DOS 顺序的盘片：每道 16 个扇区，磁道数由镜像大小定（35 道 143360 字节，40 道 163840 字节）。
 */
[[nodiscard]] constexpr Format appleDosFormat(unsigned trackCount) {
  return Format{trackCount, 16, shared::APPLE_DOS_ORDER, 254, 51200, 16, 6, 22};
}

/** 苹果 ProDOS 顺序的盘片：每道 16 个扇区，磁道数由镜像大小定。 */
[[nodiscard]] constexpr Format appleProdosFormat(unsigned trackCount) {
  return Format{trackCount, 16, shared::APPLE_PRODOS_ORDER, 254, 51200, 16, 6, 22};
}

/** 苹果 DOS 3.2 的盘片：每道 13 个扇区、35 道，镜像按物理扇区号排列，5 加 3 编码。 */
[[nodiscard]] constexpr Format appleDos32Format() {
  return Format{35, 13, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 0, 0}, 254, 50000, 128, 5, 17, Layout::sector, Encoding::fiveAndThree};
}

/** 从镜像认出盘片格式的函数；认不出（大小不对）返回空。 */
using FormatChooser = std::optional<Format> (*)(std::span<const std::uint8_t> image);

/**
 * 金字塔：大小正好是 143360 字节就是 PYRAMID_FORMAT（按扇区存放的 .dsk）；
 * 大小是 266240 字节（40 道，每道 6656 个半字节）的是 .nib。
 */
[[nodiscard]] std::optional<Format> pyramidFormatOf(std::span<const std::uint8_t> image);

/**
 * 苹果：先认 .woz（开头是 WOZ1 或 WOZ2 且是 5.25 英寸盘）；
 * 再去掉 MacBinary 头与 2IMG 头，剩下的盘片数据：
 * 大小是 116480 字节（35 道、每道 13 个扇区）的是 DOS 3.2 的盘；
 * 大小是 232960（35 道）或 266240（40 道）字节的是 .nib；
 * 大小是 35 到 40 个整磁道（4096 的整数倍）或 35 道的变体大小
 * （143105 到 143364、143403、143488 字节）的是按扇区存放的盘，扇区顺序：
 * 2IMG 头声明了就照它；否则看第 17 道：DOS 3.3 的目录扇区依次链接或
 * ProDOS 的卷目录块依次相连，在哪种顺序下成立就是哪种；
 * 都不成立时，卷目录表是 DOS 3.x 的按 DOS 顺序，块 2 是 ProDOS 卷目录头的按 ProDOS 顺序，
 * 都不是时按 DOS 顺序；
 * 2IMG 头里的卷号与锁定标志记进格式的 volume 与 locked，数据的起始位置记进 dataOffset；
 * 大小不合格返回空。
 */
[[nodiscard]] std::optional<Format> appleFormatOf(std::span<const std::uint8_t> image);

/**
 * .nib 镜像的格式：每道 6656 字节；revolutionBits 是一圈的位数（与同格式按扇区存放的镜像一致）。
 * 半字节里的同步字节 FF 读出时占 10 位，解出的位序列会比一圈长，磁道缓存按 revolutionBits 截齐，
 * 多出的部分只是间隙填充，这样固定时长的格式化写入才能像真机一样覆盖整圈。
 */
[[nodiscard]] constexpr Format nibbleFormat(unsigned trackCount, std::size_t revolutionBits) {
  return Format{trackCount, static_cast<unsigned>(NIBBLE_TRACK_BYTES / SECTOR_SIZE), {}, 254, revolutionBits, 0, 0, 0, Layout::nibble};
}

/** WOZ 镜像里的一个磁道：位序列在镜像里的偏移与位数。 */
struct WozTrack {
  std::size_t offset{0};
  std::size_t bitCount{0};
};

/** 解析后的 WOZ 镜像：四分之一磁道到磁道的对应表（-1 表示没有数据）与各磁道。 */
struct WozImage {
  std::array<std::int16_t, 160> trackMap{};
  std::vector<WozTrack> tracks;
};

/**
 * 解析 WOZ1 或 WOZ2 镜像（5.25 英寸盘）。
 * @return 镜像不合格（头不对、不是 5.25 英寸盘、缺少磁道表、磁道超出文件）时返回空。
 */
[[nodiscard]] std::optional<WozImage> parseWoz(std::span<const std::uint8_t> image);

/** 半字节换成位序列：每个半字节 8 位，高位在前；FF 当作同步字节，后面再跟两个 0 位。 */
[[nodiscard]] std::vector<std::uint8_t> nibblesToBits(std::span<const std::uint8_t> nibbles);

/**
 * 位序列换成半字节：从第一个 1 位起每 8 位一个，到位序列结束为止（末尾不足 8 位的丢弃）。
 */
[[nodiscard]] std::vector<std::uint8_t> bitsToNibbles(std::span<const std::uint8_t> bits);

/** 取出 WOZ 磁道的位序列（每个元素是 0 或 1）。 */
[[nodiscard]] std::vector<std::uint8_t> wozTrackBits(std::span<const std::uint8_t> image, const WozTrack& track);

/** 从磁盘上解出的一个扇区。 */
struct DecodedSector {
  /** 地址场里的磁道号。 */
  unsigned track{0};
  /** 地址场里的物理扇区号。 */
  unsigned physical{0};
  /** 对应的逻辑扇区号（镜像里的位置）。 */
  unsigned logical{0};
  std::array<std::uint8_t, SECTOR_SIZE> data{};
};

/**
 * 把一个磁道编成一圈位（每个元素是 0 或 1，长度 format.trackBits）。
 * @param format 盘片格式。
 * @param track 磁道号（写进地址场）。
 * @param sectors 这个磁道的全部逻辑扇区，长度必须是 format.trackBytes()。
 */
[[nodiscard]] std::vector<std::uint8_t> encodeTrack(const Format& format, unsigned track, std::span<const std::uint8_t> sectors);

/**
 * 从一圈位里解出地址场与数据场都完好的扇区。
 * 地址场校验不对、没有数据场、数据校验不对的扇区丢弃；同一个扇区出现多次时取后面的。
 * @param format 盘片格式。
 * @param bits 一圈位（每个元素是 0 或 1），首尾相接。
 */
[[nodiscard]] std::vector<DecodedSector> decodeTrack(const Format& format, std::span<const std::uint8_t> bits);

}  // namespace ember::logic::hardware::disk2
