/*
 * ------------------------------------------------------------------------
 * 名称：apple-image-container.hpp
 * 说明：苹果 5.25 英寸软盘镜像文件的外壳与扇区顺序：认出 MacBinary 头与 2IMG 头，给出盘片数据
 *       在文件里的位置与大小，把数据大小换成磁道数，按卷目录的链接认出扇区是 DOS 顺序还是
 *       ProDOS 顺序。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-05
 * 备注：软驱控制器与媒体库共用这里的判断；只处理 5.25 英寸软盘，不认硬盘大小的 2IMG；
 *       扇区顺序只看内容，不看扩展名；内容认不出时由调用方按自己的办法兜底。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace ember::shared {

/** 一个磁道的字节数：16 个扇区，每个 256 字节。 */
inline constexpr std::size_t APPLE_TRACK_BYTES = 4096;
/** 标准盘的磁道数。 */
inline constexpr unsigned APPLE_STANDARD_TRACKS = 35;
/** 能放进镜像的最大磁道数。 */
inline constexpr unsigned APPLE_MAX_TRACKS = 40;
/** .nib 镜像一个磁道的字节数。 */
inline constexpr std::size_t APPLE_NIBBLE_TRACK_BYTES = 6656;

/** 2IMG 头声明的数据格式。 */
enum class AppleDeclaredFormat : std::uint8_t {
  /** 没有 2IMG 头。 */
  None,
  /** 扇区按 DOS 顺序排列。 */
  DosOrder,
  /** 扇区按 ProDOS 顺序排列。 */
  ProDosOrder,
  /** .nib 的半字节数据。 */
  Nibble,
};

/** 镜像文件里盘片数据的位置与来历。 */
struct AppleContainer {
  /** 盘片数据在文件里的起始偏移：MacBinary 头与 2IMG 头之后。 */
  std::size_t dataOffset{0};
  /** 盘片数据的字节数：不含头与文件尾部的注释等附加内容。 */
  std::size_t dataSize{0};
  /** 2IMG 头声明的格式。 */
  AppleDeclaredFormat declared{AppleDeclaredFormat::None};
  /** 卷号：2IMG 头给出有效卷号时用它，否则是 254。 */
  std::uint8_t volume{254};
  /** 2IMG 头的锁定标志：盘片按写保护处理。 */
  bool locked{false};
};

/** 扇区顺序的判定结果。 */
enum class AppleSectorOrder : std::uint8_t {
  /** 内容里认不出来。 */
  Unknown,
  /** DOS 顺序（.dsk、.do）。 */
  Dos,
  /** ProDOS 顺序（.po）。 */
  ProDos,
};

/**
 * 认出文件开头的 MacBinary 头（128 字节）与 2IMG 头（64 字节，可以在 MacBinary 头之后），
 * 给出盘片数据的位置；两种头都没有时数据就是整个文件。头不合格时当作没有头。
 */
[[nodiscard]] AppleContainer parseAppleContainer(std::span<const std::uint8_t> file);

/**
 * 按扇区存放的盘片数据大小换成磁道数；大小不合格返回 0。
 * 合格的大小：35 到 40 个整磁道（4096 的整数倍）；
 * 35 道的变体：143105 到 143364、143403、143488 字节，
 * 磁道数是大小除以 4096 取整（不足 35 道的残缺镜像缺的磁道读作空白）。
 */
[[nodiscard]] unsigned appleSectorTrackCount(std::size_t dataSize);

/**
 * 按第 17 道的内容认出扇区顺序：DOS 3.3 的目录扇区 15 到 1 依次链接，ProDOS 的卷目录块 2 到 5
 * 的前后块号依次相连；在 DOS 顺序和 ProDOS 顺序下各查一遍，哪种顺序下链接成立就是哪种。
 * @param data 盘片数据，至少要有 18 道（目录在第 17 道），不足时判不出。
 */
[[nodiscard]] AppleSectorOrder detectAppleSectorOrder(std::span<const std::uint8_t> data);

}  // namespace ember::shared
