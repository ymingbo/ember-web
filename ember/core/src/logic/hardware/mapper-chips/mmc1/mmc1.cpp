/*
 * ------------------------------------------------------------------------
 * 名称：mmc1.cpp
 * 说明：MMC1 芯片的实现，行为见 mmc1.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mapper-chips/mmc1/mmc1.hpp"

#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::hardware::mapper_chips {

namespace {

namespace hw = contracts::hardware;

constexpr std::size_t PROGRAM_BANK_16K = 16 * 1024;
constexpr std::size_t PROGRAM_BANK_32K = 32 * 1024;
constexpr std::size_t CHARACTER_BANK_SIZE = 1024;
constexpr std::uint8_t CONTROL_PROGRAM_16K = 0x08;
constexpr std::uint8_t CONTROL_FIX_FIRST = 0x04;
constexpr std::uint8_t CONTROL_CHARACTER_4K = 0x10;
constexpr std::uint8_t CONTROL_INITIAL = 0x0C;
constexpr std::uint8_t WRITE_RESET = 0x80;

}  // namespace

Mmc1::Mmc1(const hw::Clock& clock, hw::MasterTime cycleTicks) : clock_(clock), cycleTicks_(cycleTicks) {
  if (cycleTicks_ < 1) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "MMC1 的 CPU 周期占的主时钟周期数必须大于 0");
}

void Mmc1::reset() {
  shift_ = 0;
  count_ = 0;
  control_ = CONTROL_INITIAL;
  chr0_ = 0;
  chr1_ = 0;
  prg_ = 0;
  controlWritten_ = false;
  lastWriteTime_ = -1;
}

void Mmc1::writeRegister(std::uint16_t address, std::uint8_t value) {
  const hw::MasterTime now = clock_.now();
  const bool tooSoon = lastWriteTime_ >= 0 && now - lastWriteTime_ < 2 * cycleTicks_;
  lastWriteTime_ = now;
  if (tooSoon) return;

  if ((value & WRITE_RESET) != 0) {
    shift_ = 0;
    count_ = 0;
    control_ = static_cast<std::uint8_t>(control_ | CONTROL_INITIAL);
    return;
  }

  shift_ = static_cast<std::uint8_t>((shift_ >> 1) | ((value & 1U) << 4));
  if (++count_ < 5) return;

  const std::uint8_t committed = shift_;
  shift_ = 0;
  count_ = 0;
  switch (address & 0x6000U) {
    case 0x0000:
      control_ = committed;
      controlWritten_ = true;
      break;
    case 0x2000:
      chr0_ = committed;
      break;
    case 0x4000:
      chr1_ = committed;
      break;
    default:
      prg_ = committed;
      break;
  }
}

std::size_t Mmc1::bankSize(hw::BankSpace space, std::uint16_t) const {
  if (space == hw::BankSpace::Character) return CHARACTER_BANK_SIZE;
  return (control_ & CONTROL_PROGRAM_16K) != 0 ? PROGRAM_BANK_16K : PROGRAM_BANK_32K;
}

unsigned Mmc1::bank(hw::BankSpace space, std::uint16_t address) const {
  if (space == hw::BankSpace::Character) {
    if ((control_ & CONTROL_CHARACTER_4K) != 0) return (address < 0x1000U ? chr0_ : chr1_) * 4U + ((address >> 10) & 3U);
    return (chr0_ >> 1) * 8U + ((address >> 10) & 7U);
  }
  if ((control_ & CONTROL_PROGRAM_16K) == 0) return static_cast<unsigned>(prg_ >> 1);
  if ((control_ & CONTROL_FIX_FIRST) != 0) return address < 0xC000U ? prg_ : lastProgramBank_;
  return address < 0xC000U ? 0U : prg_;
}

std::optional<hw::CircuitMirroring> Mmc1::mirroring() const {
  switch (control_ & 3U) {
    case 0:
      return hw::CircuitMirroring::Single0;
    case 1:
      return hw::CircuitMirroring::Single1;
    case 2:
      return hw::CircuitMirroring::Vertical;
    default:
      return hw::CircuitMirroring::Horizontal;
  }
}

std::vector<hw::CircuitStateField> Mmc1::state() const {
  return {{"control", control_, "$8000 控制寄存器"},
          {"chr0", chr0_, "$A000 图案页 0"},
          {"chr1", chr1_, "$C000 图案页 1"},
          {"prg", prg_, "$E000 程序页"},
          {"shift", shift_, "移位寄存器"},
          {"shiftCount", count_, "移位寄存器里已经收到的位数"}};
}

}  // namespace ember::logic::hardware::mapper_chips
