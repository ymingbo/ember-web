/*
 * ------------------------------------------------------------------------
 * 名称：disk2-card.hpp
 * 说明：苹果类扩展槽的 Disk II 软驱接口卡：16 个软开关在设备选择区，256 字节的引导 PROM 在槽 ROM 区。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-13
 * 备注：卡转接机型自己的 Disk II 控制器（软驱接在控制器上，与卡插在哪个槽无关）；
 *       控制器的状态由机型存档，卡不存；引导 PROM 必须活到本对象销毁。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "bootstrap/machines/common/expansion-card.hpp"
#include "contracts/hardware/slot-cards.hpp"
#include "logic/hardware/disk2/disk2.hpp"

namespace ember::bootstrap {

/** Disk II 软驱接口卡。 */
class Disk2Card final : public ExpansionCard {
 public:
  /** 引导 PROM 的大小。 */
  static constexpr std::size_t PROM_SIZE = 256;

  /**
   * @param slot 槽号。
   * @param disk 机型的 Disk II 控制器，必须活到本对象销毁。
   * @param bootProm 引导 PROM（13 扇区或 16 扇区），必须活到本对象销毁。
   */
  Disk2Card(unsigned slot, logic::hardware::Disk2& disk, const std::array<std::uint8_t, PROM_SIZE>& bootProm) : ExpansionCard(slot), disk_(disk), bootProm_(bootProm) {}

  [[nodiscard]] std::string_view id() const override { return contracts::hardware::CARD_DISK2; }

  std::optional<std::uint8_t> readDevice(std::uint8_t low) override { return disk_.read(low); }
  void writeDevice(std::uint8_t low, std::uint8_t value) override { disk_.write(low, value); }
  [[nodiscard]] std::optional<std::uint8_t> readSlotRom(std::uint8_t offset) const override { return bootProm_[offset]; }
  [[nodiscard]] std::span<const std::uint8_t> rom() const override { return bootProm_; }

 private:
  logic::hardware::Disk2& disk_;
  const std::array<std::uint8_t, PROM_SIZE>& bootProm_;
};

}  // namespace ember::bootstrap
