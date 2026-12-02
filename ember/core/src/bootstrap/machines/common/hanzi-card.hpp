/*
 * ------------------------------------------------------------------------
 * 名称：hanzi-card.hpp
 * 说明：苹果类机型的汉卡：槽 4 的 128K 字库卡，字库是只读的，经设备选择地址切块后
 *       在 $D000-$FFFF 窗口里把字模读给 CPU。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-03
 * 备注：寻址按中西文 dBASE II 的汉字程序（CD128）的用法实现，卡本身的资料没有收集到：
 *       设备选择地址 $C0n0-$C0nF（n 为 8 加槽号）：
 *       $C0n4-$C0n7、$C0nC-$C0nF 选字库块（块号 = 地址位 1..0 加地址位 3 左移一位，共 8 块）；
 *       $C0n0-$C0n3、$C0n8-$C0nB 里地址位 1..0 为 00、11 时卡驱动窗口，01、10 时窗口回到主板，
 *       地址位 3 选 bank 2/bank 1（与语言卡的窗口布局相同：bank 1 的 4K、bank 2 的 4K
 *       与 $E000-$FFFF 的 8K）。卡驱动窗口时对窗口的写不进卡里。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ember::bootstrap {

/** 汉卡；上电时装入字库，之后只读。 */
class HanziCard final {
 public:
  /** 一个字库块的大小。 */
  static constexpr std::size_t BLOCK_SIZE = 16 * 1024;
  /** 字库块数。 */
  static constexpr std::size_t BLOCK_COUNT = 8;
  /** 卡上字库的大小。 */
  static constexpr std::size_t MEMORY_SIZE = BLOCK_SIZE * BLOCK_COUNT;

  /** @param slot 槽号（1-7）。 */
  explicit HanziCard(unsigned slot);

  /** 上电：装入字库，复位开关。 */
  void powerOn();

  /** 复位：回到窗口归主板、块 0、bank 2。 */
  void reset();

  /** 偏移（$C000 起）是否是本卡的设备选择地址。 */
  [[nodiscard]] bool ownsRegister(std::uint8_t reg) const { return (reg & 0xF0U) == 0x80U + slot_ * 0x10U; }

  /** 访问本卡的设备选择地址（读写效果相同）。 */
  void access(std::uint8_t reg);

  /** 卡是否正在驱动 $D000-$FFFF 的读。 */
  [[nodiscard]] bool drivesWindow() const { return driveWindow_; }

  /** $D000-$FFFF 的地址在当前块与 bank 下对应的字库偏移。 */
  [[nodiscard]] std::size_t offset(std::uint16_t address) const;

  /** 卡上的字库（只读）。 */
  [[nodiscard]] const std::vector<std::uint8_t>& memory() const { return memory_; }

  /** 当前选中的字库块（0-7）。 */
  [[nodiscard]] unsigned block() const { return block_; }

 private:
  unsigned slot_;
  std::vector<std::uint8_t> memory_;
  unsigned block_{0};
  bool bank2_{true};
  bool driveWindow_{false};
};

}  // namespace ember::bootstrap
