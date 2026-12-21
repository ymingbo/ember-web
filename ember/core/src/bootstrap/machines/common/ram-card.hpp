/*
 * ------------------------------------------------------------------------
 * 名称：ram-card.hpp
 * 说明：苹果类扩展槽的汉卡：128K 内存卡（土星式，8 个 16K 内存块），出厂预装汉字字库，经设备选择地址切块后
 *       在 $D000-$FFFF 窗口里把字模读给 CPU，读写方式与语言卡相同。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-03
 * 备注：寻址按中西文 dBASE II 的汉字程序（CD128）的用法实现，卡本身的资料没有收集到：
 *       设备选择地址 $C0n0-$C0nF（n 为 8 加槽号，按卡插着的槽译码）：
 *       $C0n4-$C0n7、$C0nC-$C0nF 选内存块（块号 = 地址位 1..0 加地址位 3 左移一位，共 8 块）；
 *       $C0n0-$C0n3、$C0n8-$C0nB 里地址位 1..0 为 00、11 时卡驱动窗口（读 RAM），01、10 时窗口回到主板，
 *       地址位 3 选 bank 2/bank 1（与语言卡的窗口布局相同：bank 1 的 4K、bank 2 的 4K
 *       与 $E000-$FFFF 的 8K）；奇数地址允许写、偶数地址禁止写，写允许打开时卡接收这段空间的写。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "bootstrap/machines/common/expansion-card.hpp"
#include "contracts/hardware/slot-cards.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::bootstrap {

/** 汉卡：128K 内存卡，上电时装入字库，之后可读可写。 */
class RamCard128 final : public ExpansionCard {
 public:
  /** 一个字库块的大小。 */
  static constexpr std::size_t BLOCK_SIZE = 16 * 1024;
  /** 字库块数。 */
  static constexpr std::size_t BLOCK_COUNT = 8;
  /** 卡上字库的大小。 */
  static constexpr std::size_t MEMORY_SIZE = BLOCK_SIZE * BLOCK_COUNT;

  /** @param slot 槽号（1-7）。 */
  explicit RamCard128(unsigned slot);

  [[nodiscard]] std::string_view id() const override { return contracts::hardware::CARD_RAM128; }

  /** 上电：内存清零后装入字库，并复位开关。 */
  void powerOn() override;

  /** 复位：开关回到窗口归主板、禁止写、块 0、bank 2，内存内容保留。 */
  void reset() override;

  /** 访问本卡的设备选择地址（读写效果相同）。 */
  void access(std::uint8_t reg);

  std::optional<std::uint8_t> readDevice(std::uint8_t low) override;
  void writeDevice(std::uint8_t low, std::uint8_t value) override;

  /** 卡是否正在驱动 $D000-$FFFF 的读。 */
  [[nodiscard]] bool drivesHighRead() const override { return driveWindow_; }
  [[nodiscard]] std::uint8_t readHigh(std::uint16_t address) const override { return memory_[offset(address)]; }

  /** 卡是否接收 $D000-$FFFF 的写。 */
  [[nodiscard]] bool writesHigh() const override { return writeRam_; }

  /** 写 $D000-$FFFF 在当前块与 bank 下的内容。 */
  void writeHigh(std::uint16_t address, std::uint8_t value) override { memory_[offset(address)] = value; }

  [[nodiscard]] std::span<std::uint8_t> ram() override { return memory_; }

  /** $D000-$FFFF 的地址在当前块与 bank 下对应的卡上内存偏移。 */
  [[nodiscard]] std::size_t offset(std::uint16_t address) const;

  /** 卡上全部内存，调试读写用。 */
  [[nodiscard]] std::vector<std::uint8_t>& memory() { return memory_; }
  [[nodiscard]] const std::vector<std::uint8_t>& memory() const { return memory_; }

  /** 当前选中的内存块（0-7）。 */
  [[nodiscard]] unsigned block() const { return block_; }

  /**
   * 存档：卡上全部内存（字库也可能被程序改过）与块、
   * bank、窗口、写允许四个开关；槽号由装配决定，不存。
   */
  void saveState(contracts::hardware::StateWriter& out) const override;

  /** 读档：读回 saveState 写出的状态；块号超出范围时抛 hardware.stateCorrupt。 */
  void loadState(contracts::hardware::StateReader& in) override;

 private:
  std::vector<std::uint8_t> memory_;
  unsigned block_{0};
  bool bank2_{true};
  bool driveWindow_{false};
  bool writeRam_{false};
};

}  // namespace ember::bootstrap
