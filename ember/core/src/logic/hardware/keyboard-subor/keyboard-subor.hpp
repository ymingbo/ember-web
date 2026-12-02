/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-subor.hpp
 * 说明：小霸王 167 mapper 系列卡带（SuporV40 之类）用的矩阵键盘：接在经典 FC 的
 *       $4016-$4017 上，写 $4016 选扫描组与半字节，读 $4017 取 4 个键的状态。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-26
 * 备注：协议来自卡带固件的反汇编（bank 31 的 $8A96 起的扫描例程），与 FCEUX 定制版
 *       Simulate/KeyBoardSubor.h 的实现逐条对应：
 *       写 $4016：$05 复位（ScanNo=0、选低半），$04 扫描组加 1 并翻转半字节选择，
 *       $06 只翻转半字节选择（扫描组不变）；扫描组超过 13 回到 0。
 *       读 $4017：位 1-4 是当前扫描组与半字节对应的 4 个键，按下为 0；未使能时读出 0；
 *       第 0 组与第 10 组没有键，读出 $1E。
 *       卡带每次写 $4016 之后等 4 个 NOP 再读，这里不模拟电容延迟，写入后立即有效。
 *       本模块只管矩阵与键位，不挂总线，由主机装配里的 FcExpansionPort 接到 $4016、$4017。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace ember::logic::hardware {

/** 小霸王 167 系列卡带的矩阵键盘。 */
class KeyboardSubor final {
 public:
  /** 扫描组数（1 到 13；第 0 组是复位态，没有键）。 */
  static constexpr unsigned GROUPS = 13;
  /** 读 $4017 时本键盘驱动的位（位 1-4）。 */
  static constexpr std::uint8_t DATA_MASK = 0x1E;

  /** 写 $4016。 */
  void write(std::uint8_t value);

  /**
   * 读 $4017：返回 0xFF 起始，按下的键把位 1-4 对应位清 0。
   * 没写过 $05（未复位）时读出 0xFF，不驱动数据线。
   */
  [[nodiscard]] std::uint8_t read() const;

  /**
   * 按下或松开一个键。
   * @param code 物理键位，取 KeyboardEvent.code，如 KeyA、Enter、F8。
   * @param down 是否按下。
   * @return 键盘上有这个键位返回 true；没有时什么也不做，返回 false。
   */
  bool setKey(std::string_view code, bool down);

  /** 松开全部按键。 */
  void releaseAll() { groups_.fill(0); }

  /** 复位扫描组与半字节选择（上电与复位时）；按键保持。 */
  void reset();

  /** 当前扫描组（0 到 13），供测试。 */
  [[nodiscard]] unsigned group() const { return group_; }

  /** 当前半字节选择：false 为低半（读 $4017 位 1-4 的低 4 位来源），true 为高半。 */
  [[nodiscard]] bool highHalf() const { return highHalf_; }

  /**
   * 是否已经进入矩阵扫描（卡带写过 $05/$04/$06 之后为真）。
   *
   * 为假时读 $4017 不能覆盖手柄的位 1-4 —— 那时候键盘还没被卡带唤醒，
   * 手柄的 B/A/Select/Start 还要正常读出来。
   */
  [[nodiscard]] bool scanning() const { return enabled_; }


 private:
  /** 每组的 8 位：位 0-3 是低半的 4 个键，位 4-7 是高半的。 */
  std::array<std::uint8_t, GROUPS + 1> groups_{};
  /** 当前扫描组，0 是复位态。 */
  unsigned group_{0};
  /** 半字节选择。 */
  bool highHalf_{false};
  /** 复位（$05）之后才使能；$04、$06 也视为使能。 */
  bool enabled_{false};
};

}  // namespace ember::logic::hardware
