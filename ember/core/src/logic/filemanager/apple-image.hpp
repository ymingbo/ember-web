/*
 * ------------------------------------------------------------------------
 * 名称：apple-image.hpp
 * 说明：苹果软盘镜像的扇区顺序：把镜像文件里按 DOS 顺序或 ProDOS 顺序排列的扇区，展开成文件系统要的线性字节数组，改完再写回；识别镜像里是 DOS 3.3、ProDOS 还是 Apple Pascal。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：线性数组里第 track 道的第 k 个扇区在 (track × 每道扇区数 + k) × 256；
 *       DOS 3.3 的 k 是 DOS 逻辑扇区号，ProDOS 的 k 是 ProDOS 逻辑扇区号
 *       （相邻两个扇区组成一块，块 b 在 b × 512）；
 *       镜像文件的顺序（.dsk、.do 是 DOS 顺序，.po 是 ProDOS 顺序）与文件系统的顺序可以不同
 *       （ProDOS 的盘存成 .dsk），换算经物理扇区号；顺序按内容认，扩展名只在内容认不出时参考；
 *       16 扇区的容器是 35 到 40 道（含 35 道的变体大小，见 shared/disk/apple-image-container），
 *       文件可以带 MacBinary 头或 2IMG 头，盘片数据从 dataOffset 起；
 *       DOS 3.2 的容器是 35 道、每道 13 个扇区（116480 字节），镜像按物理扇区号排列，
 *       逻辑号与物理号相同；
 *       盘真实的道数按卷目录里的记载（DOS 的 VTOC 磁道数、ProDOS 与 Pascal 的总块数），
 *       可以小于容器的道数。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ember::logic::filemanager {

/** 扇区排列的顺序。 */
enum class AppleOrder { Dos, ProDos };

/** 苹果软盘的扇区大小。 */
inline constexpr std::size_t APPLE_SECTOR_SIZE = 256;
/** 苹果软盘每道的扇区数（16 扇区盘）。 */
inline constexpr std::size_t APPLE_SECTORS = 16;
/** DOS 3.2 盘每道的扇区数。 */
inline constexpr std::size_t APPLE_SECTORS_13 = 13;

/** 镜像里文件系统的种类。 */
enum class AppleKind { None, Dos33, Dos32, ProDos, Pascal, CpM };

/** 识别结果。 */
struct AppleIdentity {
  AppleKind kind{AppleKind::None};
  /** 镜像文件里扇区的排列顺序。 */
  AppleOrder fileOrder{AppleOrder::Dos};
  unsigned tracks{0};
  /** 盘片数据在镜像文件里的起始偏移：MacBinary 头、2IMG 头之后；没有头时是 0。 */
  std::size_t dataOffset{0};
};

/**
 * 识别镜像里的文件系统与扇区顺序：先去掉 MacBinary 头与 2IMG 头；
 * 116480 字节先按 DOS 3.2 的卷目录表认；16 扇区的盘片数据（35 到 40 个整磁道，
 * 或 35 道的变体大小）按扇区顺序试 ProDOS、DOS 3.3 与 Apple Pascal，
 * 顺序先取 2IMG 头的声明，没有声明就按第 17 道的目录链接认，认不出时按扩展名偏好，
 * 再试另一种顺序；都不是时再试 Apple CP/M（第 3 道起的64 个目录项全部合法才认，
 * 全部是 0xE5 的空目录也认）；都不是时 kind 为 None。
 * @param extension 小写扩展名，不带点；认不出顺序时 po 偏好 ProDOS 顺序，其余偏好 DOS 顺序。
 */
[[nodiscard]] AppleIdentity identifyApple(const std::vector<std::uint8_t>& image, std::string_view extension);

/**
 * 把镜像按文件系统的顺序展开成线性字节数组。
 * @param sectorsPerTrack 每道扇区数；13（DOS 3.2）时镜像按物理扇区号排列，不经交错表。
 * @param dataOffset 盘片数据在镜像文件里的起始偏移（识别结果的 dataOffset）。
 */
[[nodiscard]] std::vector<std::uint8_t> appleToLinear(const std::vector<std::uint8_t>& image, AppleOrder fileOrder, AppleOrder fsOrder, unsigned tracks, std::size_t sectorsPerTrack = APPLE_SECTORS,
                                                      std::size_t dataOffset = 0);

/** 把线性字节数组按文件系统的顺序写回镜像（镜像里的位置由文件顺序决定）；参数同 appleToLinear。 */
void appleFromLinear(std::vector<std::uint8_t>& image, const std::vector<std::uint8_t>& linear, AppleOrder fileOrder, AppleOrder fsOrder, unsigned tracks, std::size_t sectorsPerTrack = APPLE_SECTORS,
                     std::size_t dataOffset = 0);

}  // namespace ember::logic::filemanager
