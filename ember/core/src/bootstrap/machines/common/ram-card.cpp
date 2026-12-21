/*
 * ------------------------------------------------------------------------
 * 名称：ram-card.cpp
 * 说明：苹果类机型汉卡的实现（见 ram-card.hpp）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-03
 * 备注：字库按槽号放在卡里：槽号乘 32 是字模在 128K 里的偏移。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/common/ram-card.hpp"

#include <algorithm>
#include <utility>

#include "bootstrap/machines/common/hanzi-library.hpp"

namespace ember::bootstrap {

namespace {

constexpr std::uint16_t HIGH_FIRST = 0xD000;
constexpr std::uint16_t BANK_SPLIT = 0xE000;
constexpr std::size_t BANK_SIZE = 0x1000;
constexpr std::size_t UPPER_FIRST = 0x2000;
constexpr std::uint8_t BLOCK_SELECT_BIT = 0x04;
constexpr std::uint8_t BANK_SELECT_BIT = 0x08;

}  // namespace

RamCard128::RamCard128(unsigned slot) : ExpansionCard(slot), memory_(MEMORY_SIZE, 0) {}

std::optional<std::uint8_t> RamCard128::readDevice(std::uint8_t low) {
  access(low);
  return std::nullopt;
}

void RamCard128::writeDevice(std::uint8_t low, std::uint8_t value) {
  static_cast<void>(value);
  access(low);
}

void RamCard128::powerOn() {
  std::fill(memory_.begin(), memory_.end(), 0);
  std::copy(hanzi_library::LIBRARY.begin(), hanzi_library::LIBRARY.end(), memory_.begin());
  reset();
}

void RamCard128::reset() {
  block_ = 0;
  bank2_ = true;
  driveWindow_ = false;
  writeRam_ = false;
}

void RamCard128::access(std::uint8_t reg) {
  const std::uint8_t low = reg & 0x0FU;
  if ((low & BLOCK_SELECT_BIT) != 0) {
    // 块号：地址位 1..0 是低两位，地址位 3 是最高位。
    block_ = (low & 3U) | ((low & BANK_SELECT_BIT) >> 1);
    return;
  }
  bank2_ = (low & BANK_SELECT_BIT) == 0;
  // 位 1..0 为 00 与 11 时卡驱动窗口，01 与 10 时窗口回到主板。
  const unsigned mode = low & 3U;
  driveWindow_ = mode == 0 || mode == 3;
  // 奇数地址允许写，偶数地址禁止写。
  writeRam_ = (low & 1U) != 0;
}

std::size_t RamCard128::offset(std::uint16_t address) const {
  const std::size_t inBlock = address < BANK_SPLIT ? (bank2_ ? BANK_SIZE : 0U) + (address - HIGH_FIRST) : UPPER_FIRST + (address - BANK_SPLIT);
  return static_cast<std::size_t>(block_) * BLOCK_SIZE + inBlock;
}

void RamCard128::saveState(contracts::hardware::StateWriter& out) const {
  out.section(contracts::hardware::stateTag("RAMC"));
  out.bytes(memory_);
  out.u8(static_cast<std::uint8_t>(block_));
  out.boolean(bank2_);
  out.boolean(driveWindow_);
  out.boolean(writeRam_);
}

void RamCard128::loadState(contracts::hardware::StateReader& in) {
  in.section(contracts::hardware::stateTag("RAMC"));
  std::vector<std::uint8_t> memory(MEMORY_SIZE);
  in.bytes(memory);
  const std::uint8_t block = in.u8();
  const bool bank2 = in.boolean();
  const bool driveWindow = in.boolean();
  const bool writeRam = in.boolean();
  if (block >= BLOCK_COUNT) throw contracts::hardware::StateReader::corrupt("汉卡的内存块号超出范围");
  memory_ = std::move(memory);
  block_ = block;
  bank2_ = bank2;
  driveWindow_ = driveWindow;
  writeRam_ = writeRam;
}

}  // namespace ember::bootstrap
