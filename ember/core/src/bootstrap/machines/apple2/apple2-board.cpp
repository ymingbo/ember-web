/*
 * ------------------------------------------------------------------------
 * 名称：apple2-board.cpp
 * 说明：苹果 II/II+ 主板的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-29
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/apple2/apple2-board.hpp"

#include "bootstrap/machines/common/z80-card.hpp"

#include <optional>
#include <string>
#include <utility>

#include "bootstrap/machines/common/dram-power-up.hpp"
#include "bootstrap/machines/common/ram-card.hpp"
#include "contracts/hardware/button-input.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

constexpr std::uint16_t IO_FIRST = 0xC000;
constexpr std::uint16_t SLOT_ROM_FIRST = 0xC100;
constexpr std::uint16_t SLOT_ROM_LAST = 0xC7FF;
constexpr std::uint16_t HIGH_FIRST = 0xD000;
/** 槽 6 的 Disk II 接口卡引导 PROM 在 $C600-$C6FF。 */
constexpr std::uint16_t BOOT_PROM_FIRST = 0xC600;
constexpr std::uint16_t BOOT_PROM_LAST = 0xC6FF;
/** 模拟手柄的计时：每个计数占的 CPU 周期数，加上计时开始的固定延迟。 */
constexpr std::int64_t PADDLE_CYCLES_PER_COUNT = 11;
constexpr std::int64_t PADDLE_BASE_CYCLES = 11;
/** 手柄的方向换成模拟手柄的值。 */
constexpr std::uint8_t PADDLE_LOW = 0;
constexpr std::uint8_t PADDLE_CENTER = 128;
constexpr std::uint8_t PADDLE_HIGH = 255;

/** $C0xx 里各个寄存器组的起点（高 4 位）。 */
constexpr std::uint8_t GROUP_KEYBOARD = 0x0;
constexpr std::uint8_t GROUP_STROBE = 0x1;
constexpr std::uint8_t GROUP_CASSETTE_OUT = 0x2;
constexpr std::uint8_t GROUP_SPEAKER = 0x3;
constexpr std::uint8_t GROUP_VIDEO = 0x5;
constexpr std::uint8_t GROUP_INPUT = 0x6;
constexpr std::uint8_t GROUP_PADDLE_TRIGGER = 0x7;
constexpr std::uint8_t GROUP_LANGUAGE_CARD = 0x8;
constexpr std::uint8_t GROUP_PRINTER = 0x9;
constexpr std::uint8_t GROUP_RAM_CARD = 0xC;
constexpr std::uint8_t GROUP_DISK = 0xE;

}  // namespace

Apple2Board::Apple2Board(std::vector<std::uint8_t> rom, const std::array<std::uint8_t, 256>& bootProm, const hw::Clock& clock, logic::hardware::KeyboardApple2& keyboard, logic::hardware::Disk2& disk,
                         logic::hardware::Speaker1Bit& speaker, hw::TapeLine& tape, hw::ParallelPort& parallel, hw::MasterTime cpuTicksPerCycle)
    : clock_(clock),
      keyboard_(keyboard),
      disk_(disk),
      speaker_(speaker),
      tape_(tape),
      printerCard_(parallel),
      cpuTicksPerCycle_(cpuTicksPerCycle),
      rom_(std::move(rom)),
      bootProm_(bootProm),
      ram_(RAM_SIZE, 0),
      languageCard_(LANGUAGE_CARD_SIZE, 0) {
  if (rom_.size() != ROM_SIZE) {
    throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "苹果 II 的 ROM 必须是 " + std::to_string(ROM_SIZE) + " 字节，收到 " + std::to_string(rom_.size()) + " 字节");
  }
}

void Apple2Board::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("AP2B"));
  out.block(ram_);
  out.block(languageCard_);
  out.boolean(switches_.text);
  out.boolean(switches_.mixed);
  out.boolean(switches_.page2);
  out.boolean(switches_.hires);
  for (const bool annunciator : switches_.annunciators) out.boolean(annunciator);
  out.boolean(switches_.lcReadRam);
  out.boolean(switches_.lcWriteRam);
  out.boolean(switches_.lcBank2);
  out.u32(switches_.lcPreWrite);
  out.boolean(tapeOutput_);
  out.boolean(button0_);
  out.boolean(button1_);
  out.bytes(paddleValues_);
  out.i64(paddleTrigger_);
}

void Apple2Board::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("AP2B"));
  in.fillBlock(ram_);
  in.fillBlock(languageCard_);
  switches_.text = in.boolean();
  switches_.mixed = in.boolean();
  switches_.page2 = in.boolean();
  switches_.hires = in.boolean();
  for (bool& annunciator : switches_.annunciators) annunciator = in.boolean();
  switches_.lcReadRam = in.boolean();
  switches_.lcWriteRam = in.boolean();
  switches_.lcBank2 = in.boolean();
  switches_.lcPreWrite = in.u32();
  tapeOutput_ = in.boolean();
  button0_ = in.boolean();
  button1_ = in.boolean();
  in.bytes(paddleValues_);
  paddleTrigger_ = in.i64();
}

void Apple2Board::reset(bool power) {
  if (power) {
    // 真机的 DRAM 上电不归零：填入固定种子的伪随机值，开机画面是每次相同的杂字符。
    const std::uint32_t state = fillDramPowerUp(ram_, 0x1D872B41U);
    fillDramPowerUp(languageCard_, state);
  }
  switches_ = Switches{};
  tapeOutput_ = false;
  paddleTrigger_ = -1'000'000'000;
  if (power) printerCard_.powerOn();
}

// ---------------------------------------------------------------- 译码

Apple2Board::Location Apple2Board::locateRead(std::uint16_t address) const {
  using Kind = Location::Kind;
  if (address < IO_FIRST) return {Kind::Ram, address};
  if (address < SLOT_ROM_FIRST) return {Kind::Register, static_cast<std::size_t>(address - IO_FIRST)};
  if (address <= SLOT_ROM_LAST) {
    if (address >= BOOT_PROM_FIRST && address <= BOOT_PROM_LAST) return {Kind::BootProm, static_cast<std::size_t>(address - BOOT_PROM_FIRST)};
    if (PrinterCard::ownsStatus(address)) return {Kind::Register, static_cast<std::size_t>(address - IO_FIRST)};
    if (PrinterCard::ownsRom(address)) return {Kind::PrinterRom, static_cast<std::size_t>(address - PrinterCard::ROM_FIRST)};
    return {Kind::None, 0};
  }
  // $C800-$CFFF 是接口卡的扩展 ROM 区，没有卡用。
  if (address < HIGH_FIRST) return {Kind::None, 0};
  // 汉卡驱动 $D000-$FFFF 的读时优先于主板自己的语言卡与 ROM。
  if (ramCard_ != nullptr && ramCard_->drivesWindow()) return {Kind::RamCard, ramCard_->offset(address)};
  if (switches_.lcReadRam) return {Kind::LanguageCard, languageCardOffset(address)};
  return {Kind::Rom, static_cast<std::size_t>(address - HIGH_FIRST)};
}

std::size_t Apple2Board::languageCardOffset(std::uint16_t address) const {
  if (address < 0xE000) return (switches_.lcBank2 ? 0x1000U : 0U) + (address - HIGH_FIRST);
  return 0x2000U + (address - 0xE000U);
}

// ---------------------------------------------------------------- 总线

hw::BusRead Apple2Board::read(std::uint16_t address) {
  const Location where = locateRead(address);
  switch (where.kind) {
    case Location::Kind::Ram:
      return hw::driveBus(ram_[where.offset]);
    case Location::Kind::LanguageCard:
      return hw::driveBus(languageCard_[where.offset]);
    case Location::Kind::RamCard:
      return hw::driveBus(ramCard_->memory()[where.offset]);
    case Location::Kind::Rom:
      return hw::driveBus(rom_[where.offset]);
    case Location::Kind::BootProm:
      return hw::driveBus(bootProm_[where.offset]);
    case Location::Kind::Register:
      if (where.offset >= 0x100) return hw::driveBus(printerCard_.status(static_cast<std::uint8_t>(where.offset & 0x0FU)));
      return readIo(static_cast<std::uint8_t>(where.offset), true);
    case Location::Kind::PrinterRom:
      return hw::driveBus(printerCard_.romByte(where.offset));
    case Location::Kind::None:
      break;
  }
  // 空槽与扩展 ROM 区没有设备驱动数据线，读到的是视频扫描器正在取的字节（浮空总线）。
  return hw::driveBus(floatingBus());
}

hw::BusRead Apple2Board::peek(std::uint16_t address) {
  const Location where = locateRead(address);
  if (where.kind == Location::Kind::Register && where.offset < 0x100) return readIo(static_cast<std::uint8_t>(where.offset), false);
  return read(address);
}

void Apple2Board::write(std::uint16_t address, std::uint8_t value) {
  if (address < IO_FIRST) {
    ram_[address] = value;
    return;
  }
  if (address < SLOT_ROM_FIRST) {
    writeIo(static_cast<std::uint8_t>(address - IO_FIRST), value);
    return;
  }
  if (address < HIGH_FIRST) {
    // 槽 4 的 Z80 卡：写 $C400-$C4FF 翻转活动 CPU；其余槽 ROM 区的写忽略。
    if (z80Card_ != nullptr && address >= 0xC400 && address <= 0xC4FF) z80Card_->toggle();
    return;
  }
  // 汉卡写允许打开时接收这段空间的写。
  if (ramCard_ != nullptr && ramCard_->writesRam()) ramCard_->write(address, value);
  if (switches_.lcWriteRam) languageCard_[languageCardOffset(address)] = value;
}

// ---------------------------------------------------------------- $C000-$C0FF

bool Apple2Board::statusFlag(std::uint8_t reg) const {
  switch (reg & 0x0FU) {
    case 0x1:
      return switches_.lcBank2;
    case 0x2:
      return switches_.lcReadRam;
    default:
      // 其余状态位是 //e 的开关，这两种机型上没有。
      return false;
  }
}

bool Apple2Board::paddleTiming(unsigned paddle) const {
  const hw::MasterTime limit = (PADDLE_BASE_CYCLES + PADDLE_CYCLES_PER_COUNT * paddleValues_[paddle]) * cpuTicksPerCycle_;
  return clock_.now() - paddleTrigger_ < limit;
}

hw::BusRead Apple2Board::readIo(std::uint8_t reg, bool side) {
  const std::uint8_t group = reg >> 4;
  switch (group) {
    case GROUP_KEYBOARD:
      return hw::driveBus(keyboard_.data());
    case GROUP_STROBE: {
      const std::uint8_t key = keyboard_.data() & 0x7FU;
      if (reg == 0x10) {
        const bool anyKey = keyboard_.anyKeyDown();
        if (side) keyboard_.clearStrobe();
        return hw::driveBus(static_cast<std::uint8_t>(key | (anyKey ? 0x80U : 0U)));
      }
      return hw::driveBus(static_cast<std::uint8_t>(key | (statusFlag(reg) ? 0x80U : 0U)));
    }
    case GROUP_CASSETTE_OUT:
      if (side) {
        tapeOutput_ = !tapeOutput_;
        tape_.drive(tapeOutput_);
      }
      return hw::driveBus(floatingBus());
    case GROUP_SPEAKER:
      if (side) speaker_.toggle(clock_.now());
      return hw::driveBus(floatingBus());
    case GROUP_VIDEO:
      if (side) accessVideoSwitch(reg);
      return hw::driveBus(floatingBus());
    case GROUP_INPUT: {
      // 游戏输入只驱动位 7，低 7 位是浮空总线。
      const auto input = [&](bool level) { return hw::driveBus(static_cast<std::uint8_t>((level ? 0x80U : 0U) | (floatingBus() & 0x7FU))); };
      switch (reg & 0x07U) {
        case 0x0:
          return input(side && tape_.level());
        case 0x1:
          return input(button0_ || keyboard_.openApple());
        case 0x2:
          return input(button1_ || keyboard_.solidApple());
        case 0x3:
          // 第三个输入接的是 Shift 键。
          return input(keyboard_.shiftDown());
        default:
          return input(paddleTiming((reg & 0x07U) - 4U));
      }
    }
    case GROUP_PADDLE_TRIGGER:
      if (side) paddleTrigger_ = clock_.now();
      return hw::driveBus(floatingBus());
    case GROUP_LANGUAGE_CARD:
      if (side) accessLanguageCard(reg, false);
      return hw::driveBus(floatingBus());
    case GROUP_RAM_CARD:
      if (side && ramCard_ != nullptr && ramCard_->ownsRegister(reg)) ramCard_->access(reg);
      return hw::driveBus(floatingBus());
    case GROUP_DISK: {
      if (!side) return hw::releaseBus();
      const std::optional<std::uint8_t> value = disk_.read(reg & 0x0FU);
      return value.has_value() ? hw::driveBus(*value) : hw::driveBus(floatingBus());
    }
    default:
      return hw::driveBus(floatingBus());
  }
}

std::uint8_t Apple2Board::floatingBus() const { return video_ != nullptr ? video_->floatingBusByte() : 0; }

void Apple2Board::writeIo(std::uint8_t reg, std::uint8_t value) {
  const std::uint8_t group = reg >> 4;
  switch (group) {
    case GROUP_STROBE:
      if (reg == 0x10) keyboard_.clearStrobe();
      break;
    case GROUP_CASSETTE_OUT:
      tapeOutput_ = !tapeOutput_;
      tape_.drive(tapeOutput_);
      break;
    case GROUP_SPEAKER:
      speaker_.toggle(clock_.now());
      break;
    case GROUP_VIDEO:
      accessVideoSwitch(reg);
      break;
    case GROUP_PADDLE_TRIGGER:
      paddleTrigger_ = clock_.now();
      break;
    case GROUP_LANGUAGE_CARD:
      accessLanguageCard(reg, true);
      break;
    case GROUP_RAM_CARD:
      if (ramCard_ != nullptr && ramCard_->ownsRegister(reg)) ramCard_->access(reg);
      break;
    case GROUP_PRINTER:
      if (reg == PrinterCard::DATA_REGISTER) printerCard_.writeData(value);
      else if (reg == PrinterCard::TEXT_REGISTER) printerCard_.writeText(value);
      break;
    case GROUP_DISK:
      disk_.write(reg & 0x0FU, value);
      break;
    default:
      break;
  }
}

void Apple2Board::accessVideoSwitch(std::uint8_t reg) {
  const bool on = (reg & 1U) != 0;
  switch ((reg & 0x0FU) >> 1) {
    case 0:
      switches_.text = on;
      break;
    case 1:
      switches_.mixed = on;
      break;
    case 2:
      switches_.page2 = on;
      break;
    case 3:
      switches_.hires = on;
      break;
    default:
      switches_.annunciators[((reg & 0x0FU) >> 1) - 4U] = on;
      break;
  }
}

void Apple2Board::accessLanguageCard(std::uint8_t reg, bool write) {
  switches_.lcBank2 = (reg & 0x08U) == 0;
  // 写访问只换 bank，不改读/写模式与写允许计数。
  if (write) return;
  // A1A0 为 00 与 11 读 RAM，01 与 10 读 ROM。
  const unsigned mode = reg & 3U;
  switches_.lcReadRam = mode == 0 || mode == 3;
  // 真机规则：连续两次读奇数地址才打开写允许；读偶数地址立即禁止写并清零计数。
  if ((reg & 1U) != 0) {
    if (switches_.lcPreWrite < 2) ++switches_.lcPreWrite;
    switches_.lcWriteRam = switches_.lcPreWrite >= 2;
  } else {
    switches_.lcPreWrite = 0;
    switches_.lcWriteRam = false;
  }
}

// ---------------------------------------------------------------- 视频与手柄

logic::hardware::Apple2VideoMode Apple2Board::videoMode() const {
  logic::hardware::Apple2VideoMode mode;
  mode.text = switches_.text;
  mode.mixed = switches_.mixed;
  mode.page2 = switches_.page2;
  mode.hires = switches_.hires;
  return mode;
}

void Apple2Board::setPaddles(std::uint8_t buttons) {
  button0_ = (buttons & hw::pad_button::A) != 0;
  button1_ = (buttons & hw::pad_button::B) != 0;
  const auto axis = [buttons](std::uint8_t low, std::uint8_t high) { return (buttons & low) != 0 ? PADDLE_LOW : ((buttons & high) != 0 ? PADDLE_HIGH : PADDLE_CENTER); };
  paddleValues_[0] = axis(hw::pad_button::LEFT, hw::pad_button::RIGHT);
  paddleValues_[1] = axis(hw::pad_button::UP, hw::pad_button::DOWN);
}

}  // namespace ember::bootstrap