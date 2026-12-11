/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-subor.hpp
 * 说明：小霸王式的半边矩阵键盘：接在 $4016、$4017 上，
 *       经 $4016 选扫描位置与半边、$4017 读 4 个键的状态；
 *       有两张键位表（小霸王、步步高）与几种接线方式，键位按 PC 键盘的物理位置对应键位名。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-17
 * 备注：写 $4016 时只有位 2 为 1 才是扫描控制：$05 回到起点（位置 0，取后半边），
 *       $04 位置加 1（过了最后一个位置回到 0）并翻转半边，$06 只翻转半边；
 *       位置 1-13 每个位置有两个半边（前半边在位置刚加 1 之后，
 *       后半边再翻转一次之后），每个半边 4 个键，
 *       读 $4017 位 1-4，按下为 0，没有键按下时为 1；位置 0 没有键；
 *       位置 10 的前半边没有键，后半边的第 1 个键恒为按下（“扩展键盘”标志，见 Layout）；
 *       固件每个位置先写 $04 读前半边，再写 $06 读后半边，
 *       位置 9 之后多发一对 $04、$06 跳过位置 10；
 *       完整接线（Full、FullAltAtPause）按两条线的边沿扫描：位 0 由 1 变 0 回到位置 1 的前半边，
 *       位 1 由 1 变 0 位置加 1（过了位置 13 回到位置 1），位 1 为 1 时读后半边，
 *       所以固件先写 $06 再写 $04 也能扫描（每一对让位置加 1，读到的是前半边）；
 *       小霸王键位表：空格键接在位置 9 与位置 13 两处，按下时两处同时为按下，Ctrl、Alt 只接左边的；
 *       步步高键位表：左右两个 Shift、Ctrl、Alt 各对应同一个键，Enter 与小键盘的 Enter 是同一个键；
 *       本模块只管矩阵与键位，不挂总线，由主机装配或卡带设备接到 $4016、$4017。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

#include "contracts/hardware/state-stream.hpp"

namespace ember::logic::hardware {

/** 小霸王式的半边矩阵键盘。 */
class KeyboardSubor final {
 public:
  /** 键位表。 */
  enum class KeyTable : std::uint8_t { Subor, Bbg };

  /**
   * 键盘的接线：
   * Full：完整的 13 个位置，位置 10 的后半边有“扩展键盘”标志；
   * Reduced：精简键盘，有键的位置只到 9，计数过了 9 回到 0，走不到“扩展键盘”标志；
   * Extended：计数走满 13 个位置，有“扩展键盘”标志，Alt 与 Pause 互换位置
   *   （Alt 在位置 13 前半边第 3 个键，
   *   Pause 在位置 11 前半边第 1 个键），位置 13 的第二个空格键没有接；
   * FullAltAtPause：完整的 13 个位置，Alt 与 Pause 互换位置（同 Extended），没有“扩展键盘”标志。
   * 接线只按小霸王键位表的位置换算，步步高键位表只用 Full。
   */
  enum class Layout : std::uint8_t { Full, Reduced, Extended, FullAltAtPause };

  /** 有键的扫描位置个数（位置 1 到 13）。 */
  static constexpr unsigned POSITIONS = 13;
  /** 读 $4017 时本键盘驱动的位（位 1-4）。 */
  static constexpr std::uint8_t DATA_MASK = 0x1E;

  /**
   * @param table 键位表，默认小霸王键位表。
   */
  explicit KeyboardSubor(KeyTable table = KeyTable::Subor);

  /**
   * 改成某种接线，按键保持，扫描位置回到起点；默认是 Full。
   *
   * @param layout 接线。
   * @param altAtEnd 是否把 Alt 也接在 End 键的位置（位置 2 前半边第 4 个键），只对 Reduced 有意义。
   */
  void setLayout(Layout layout, bool altAtEnd = false);

  /** 写 $4016：只处理位 2 为 1 的写入。 */
  void write(std::uint8_t value);

  /** 读 $4017 的位 1-4（其余位为 0）：按下的键为 0，没有键按下为 1；读不改变状态。 */
  [[nodiscard]] std::uint8_t read() const;

  /**
   * 按下或松开一个键。
   *
   * @param code 物理键位，取 KeyboardEvent.code，如 KeyA、Enter、F8。
   * @param down 是否按下。
   * @return 键位表里有这个键返回 true；没有时什么也不做，返回 false。
   */
  bool setKey(std::string_view code, bool down);

  /** 松开全部按键。 */
  void releaseAll();

  /** 复位扫描位置与半边（上电与复位时）；按键保持。 */
  void reset();

  /** 存档：每个键位是否按下与扫描状态；键位表与接线由装配决定，不存。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("KBSU"));
    out.u32(static_cast<std::uint32_t>(pressed_.size()));
    for (const bool down : pressed_) out.boolean(down);
    out.u32(position_);
    out.boolean(firstHalf_);
    out.boolean(strobe_);
    out.boolean(halfLineHigh_);
    out.u32(row_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("KBSU"));
    if (in.u32() != pressed_.size()) throw contracts::hardware::StateReader::corrupt("键盘的键位表与存档不同");
    for (std::size_t index = 0; index < pressed_.size(); ++index) pressed_[index] = in.boolean();
    position_ = in.u32();
    firstHalf_ = in.boolean();
    strobe_ = in.boolean();
    halfLineHigh_ = in.boolean();
    row_ = in.u32();
    if (position_ > POSITIONS || row_ >= POSITIONS) throw contracts::hardware::StateReader::corrupt("键盘的扫描位置超出范围");
    rebuildMatrix();
  }

 private:
  /** 重新由按下的键位算出矩阵。 */
  void rebuildMatrix();
  /** 完整接线的扩描：位 0 下降沿回到位置 1 的前半边，位 1 下降沿位置加 1。 */
  void writeByEdges(std::uint8_t value);
  /** 当前接线下最后一个有键的扫描位置。 */
  [[nodiscard]] unsigned lastPosition() const;

  /** 精简键盘最后一个有键的扫描位置。 */
  static constexpr unsigned REDUCED_POSITIONS = 9;

  /** 键位表。 */
  KeyTable table_;
  /** 接线。 */
  Layout layout_{Layout::Full};
  /** 精简键盘是否把 Alt 也接在 End 的位置。 */
  bool altAtEnd_{false};
  /** 每个键位是否按下，下标同键位表。 */
  std::vector<bool> pressed_;
  /** 矩阵：下标 [位置][0 前半边 1 后半边]，每个半边 4 位，1 表示按下。 */
  std::array<std::array<std::uint8_t, 2>, POSITIONS + 1> matrix_{};
  /** 当前扫描位置，0 到 13。 */
  unsigned position_{0};
  /** 当前是否在前半边。 */
  bool firstHalf_{false};
  /** 完整接线：上一次写入的位 0（位置计数回到起点要看它的下降沿）。 */
  bool strobe_{false};
  /** 完整接线：上一次写入的位 1，为 1 时读后半边。 */
  bool halfLineHigh_{false};
  /** 完整接线：当前行，从 0 计，对应位置为行号加 1。 */
  unsigned row_{0};
};

}  /* namespace ember::logic::hardware */
