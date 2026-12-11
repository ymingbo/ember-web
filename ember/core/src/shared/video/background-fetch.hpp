/*
 * ------------------------------------------------------------------------
 * 名称：background-fetch.hpp
 * 说明：从 PPU 读显存的地址序列里认出背景图块的取指：记住最近一次名称表字节的地址，
 *       并认出紧跟在属性字节之后的两次图案表读取是背景的；显示类电路与整机主板共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：背景图块的取指顺序是名称表字节、属性字节、
 *       图案低位平面、图案高位平面；精灵的图案读取之前没有属性字节，
 *       所以不算背景；CPU 经 $2007 读写显存的地址也经过这里：
 *       CPU 读过属性字节之后紧接的两次图案表访问
 *       同样会被当作背景读取，只在渲染期间读属性字节的程序不受影响。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>

namespace ember::shared::video {

/** 图案表与名称表的分界：$2000 以下是图案表。 */
inline constexpr std::uint16_t PATTERN_TABLE_END = 0x2000;
/** 名称表区间 $2000-$2FFF（$3000-$3EFF 是它的镜像，PPU 取指不经过那里）。 */
inline constexpr std::uint16_t NAMETABLE_FIRST = 0x2000;
inline constexpr std::uint16_t NAMETABLE_END = 0x3000;

/** 名称表页内属性表的起点：页内偏移 $3C0 及以上是属性字节。 */
inline constexpr std::uint16_t NAMETABLE_PAGE_MASK = 0x3FF;
inline constexpr std::uint16_t ATTRIBUTE_OFFSET = 0x3C0;

/**
 * 名称表地址所在的带：屏幕从上到下分成四带，每带 8 行图块，带号是名称表地址的位 9-8。
 *
 * @param nametableAddress 名称表字节的地址。
 * @return 带号 0 到 3。
 */
[[nodiscard]] constexpr std::uint8_t nametableBand(std::uint16_t nametableAddress) {
  constexpr unsigned BAND_SHIFT = 8;
  constexpr unsigned BAND_MASK = 0x03;
  return static_cast<std::uint8_t>((nametableAddress >> BAND_SHIFT) & BAND_MASK);
}

/**
 * 是不是名称表里图块号字节的地址（不含属性字节）。
 *
 * @param address PPU 地址。
 * @return 在 $2000-$2FFF 内且页内偏移小于 $3C0 时为 true。
 */
[[nodiscard]] constexpr bool isTileAddress(std::uint16_t address) {
  return address >= NAMETABLE_FIRST && address < NAMETABLE_END && (address & NAMETABLE_PAGE_MASK) < ATTRIBUTE_OFFSET;
}

/** 背景取指的识别。 */
class BackgroundFetch {
 public:
  /** 清空（上电时）。 */
  void reset() {
    tileAddress_ = 0;
    pendingPatterns_ = 0;
    background_ = false;
  }

  /**
   * PPU 读显存之前调用。
   *
   * @param address PPU 地址（$0000-$3EFF）；$2000 及以上按页内偏移分成图块号字节与属性字节。
   */
  void observe(std::uint16_t address) {
    if (address < PATTERN_TABLE_END) {
      background_ = pendingPatterns_ > 0;
      if (pendingPatterns_ > 0) --pendingPatterns_;
      return;
    }
    background_ = false;
    if ((address & NAMETABLE_PAGE_MASK) >= ATTRIBUTE_OFFSET) {
      pendingPatterns_ = PATTERNS_PER_TILE;
    } else {
      tileAddress_ = address;
      pendingPatterns_ = 0;
    }
  }

  /** 刚观察到的这次图案表读取是不是背景的。 */
  [[nodiscard]] bool background() const { return background_; }

  /** 最近一次名称表字节的地址（背景图块的位置）。 */
  [[nodiscard]] std::uint16_t tileAddress() const { return tileAddress_; }

  /** 识别进度，供存档：名称表字节地址、还没有读的背景图案读取次数、当前这次是不是背景的。 */
  struct Progress {
    std::uint16_t tileAddress;
    std::uint8_t pendingPatterns;
    bool background;
  };
  [[nodiscard]] Progress progress() const { return {tileAddress_, pendingPatterns_, background_}; }
  /** 恢复识别进度；次数超过一个图块要读的字节数时返回 false 且不改变状态。 */
  bool restore(const Progress& progress) {
    if (progress.pendingPatterns > PATTERNS_PER_TILE) return false;
    tileAddress_ = progress.tileAddress;
    pendingPatterns_ = progress.pendingPatterns;
    background_ = progress.background;
    return true;
  }

 private:
  /** 一个图块背景要读的图案字节数：低位平面与高位平面。 */
  static constexpr std::uint8_t PATTERNS_PER_TILE = 2;

  /** 最近一次名称表字节的地址。 */
  std::uint16_t tileAddress_{0};
  /** 属性字节之后还没有读的背景图案读取次数（0 到 2）。 */
  std::uint8_t pendingPatterns_{0};
  /** 当前这次图案表读取是不是背景的。 */
  bool background_{false};
};

}  /* namespace ember::shared::video */
