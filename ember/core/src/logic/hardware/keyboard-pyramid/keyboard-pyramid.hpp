/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-pyramid.hpp
 * 说明：逐列读出的矩阵键盘：写 $4016 选行选列，读 $4017 位 1 逐个读出当前行里的键；
 *       有三种扫描写法：金字塔（13 行）、泽诚（11 行）与金旺（泽诚的键位表，扫描写法不同）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：金字塔写法：写 0 或 1 回到第 0 行，2 回到第 0 列，
 *       6 或 7 换到下一行（过了第 12 行回到第 0 行），
 *       其他值不起作用；读一次得到当前行、当前列的键并让列加 1，列超过 7 时没有键；
 *       泽诚写法：写 $00 回到第 0 行并改由 $06 换行，$05 回到第 0 行并改由 $03 换行，
 *       $02 与 $07 让列回到 0；由 $06 换行时 $03 让列回到 0；过了第 12 行回到第 0 行；
 *       行号超过 10 时读不到键，列也不动；
 *       金旺写法：写 $07 回到第 0 行，$04 让列回到 0，$05 换到下一行（过了第 12 行回到第 0 行），
 *       行号超过 9 时读不到键，列也不动；
 *       读出的极性：金字塔与泽诚写法键按下为 1，金旺写法键按下为 0（没有键也读出 1）；
 *       键位按 PC 键盘的物理位置对应键位名，左右两个 Shift、Ctrl、Alt 对应同一个键；
 *       本模块只管矩阵与键位，不挂总线，由主机装配或卡带设备接到 $4016、$4017。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "contracts/hardware/state-stream.hpp"
namespace ember::logic::hardware {

/** 逐列读出的矩阵键盘。 */
class KeyboardPyramid final {
 public:
  /** 扫描写法。 */
  enum class Protocol : std::uint8_t { Pyramid, Zecheng, Kingwon };

  /** 矩阵最多的行数（金字塔写法）。 */
  static constexpr unsigned ROWS = 13;
  /** 矩阵的列数。 */
  static constexpr unsigned COLUMNS = 8;
  /** 读 $4017 时本键盘驱动的位（位 1）。 */
  static constexpr std::uint8_t DATA_MASK = 0x02;

  /**
   * @param protocol 扫描写法，决定键位表、写 $4016 的命令与读出的极性；默认金字塔写法。
   */
  explicit KeyboardPyramid(Protocol protocol = Protocol::Pyramid) : protocol_(protocol) {}

  /** 写 $4016：按扫描写法移动行与列。 */
  void write(std::uint8_t value);

  /** 读 $4017 位 1：当前行、当前列的键，随后列加 1（读不到键的行不动）。 */
  [[nodiscard]] std::uint8_t read();

  /** 与 read 读出同样的值，但不移动列，供调试读取。 */
  [[nodiscard]] std::uint8_t peek() const;

  /**
   * 按下或松开一个键。
   *
   * @param code 物理键位，取 KeyboardEvent.code。
   * @param down 是否按下。
   * @return 键位表里有这个键返回 true；没有时什么也不做，返回 false。
   */
  bool setKey(std::string_view code, bool down);

  /** 松开全部按键。 */
  void releaseAll() { rows_.fill(0); }

  /** 行列计数器回到第 0 行第 0 列（上电与复位时）；按键保持。 */
  void reset();

  /** 存档：按键矩阵与行列计数器；扫描写法由装配决定，不存。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("KBPY"));
    out.bytes(rows_);
    out.u32(row_);
    out.u32(column_);
    out.boolean(stepBySix_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("KBPY"));
    in.bytes(rows_);
    row_ = in.u32();
    column_ = in.u32();
    stepBySix_ = in.boolean();
    if (row_ >= ROWS) throw contracts::hardware::StateReader::corrupt("键盘的当前行超出范围");
  }

 private:
  /** 当前行读得到键时，列 column 的键是否按下；读不到键的行返回 false。 */
  [[nodiscard]] bool pressedAt(unsigned column) const;
  /** 当前行是否读得到键。 */
  [[nodiscard]] bool rowReadable() const;
  /** 把一个键按状态换成 $4017 的值（金旺写法反相）。 */
  [[nodiscard]] std::uint8_t output(bool pressed) const;

  /** 扫描写法。 */
  Protocol protocol_;
  /** 每行 8 位，位 n 是列 n 的键（按下为 1）。 */
  std::array<std::uint8_t, ROWS> rows_{};
  /** 当前选中的行。 */
  unsigned row_{0};
  /** 下一次读取的列。 */
  unsigned column_{0};
  /** 泽诚写法：写过 $00 之后由 $06 换行、$03 让列回到 0；写过 $05 之后由 $03 换行。 */
  bool stepBySix_{false};
};

}  /* namespace ember::logic::hardware */
