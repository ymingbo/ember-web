/*
 * ------------------------------------------------------------------------
 * 名称：cec-board.cpp
 * 说明：中华学习机主板（CEC-I、CEC-E、CEC-2000）的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/cec/cec-board.hpp"

#include "bootstrap/machines/common/z80-card.hpp"

#include <optional>
#include <string>
#include <utility>

#include "bootstrap/machines/cec/cec-font.hpp"
#include "bootstrap/machines/common/dram-power-up.hpp"
#include "bootstrap/machines/common/printer-card.hpp"
#include "bootstrap/machines/common/ram-card.hpp"
#include "contracts/hardware/button-input.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

constexpr std::uint16_t IO_FIRST = 0xC000;
constexpr std::uint16_t SLOT_ROM_FIRST = 0xC100;
constexpr std::uint16_t HIGH_FIRST = 0xD000;
constexpr std::uint16_t SLOT_THREE_FIRST = 0xC300;
constexpr std::uint16_t SLOT_THREE_LAST = 0xC3FF;
constexpr std::uint16_t WINDOW_FIRST = 0x8000;
constexpr std::uint16_t EXTENSION_FIRST = 0x4000;
/** $C0B0 的位 5：辅存读开关为 1 时 $8000-$BFFF 读 LOGO（1）还是汉字表（0）。 */
constexpr std::uint8_t AUX_SELECT_LOGO = 0x20;
/** $C0B0 的位 4：允许彩色（1）还是单色（0）。 */
constexpr std::uint8_t AUX_COLOR_ENABLE = 0x10;
/** $C0B0 的低 4 位：汉字字库的页（bank）号。 */
constexpr std::uint8_t LIBRARY_BANK_MASK = 0x0F;
/** 内置串口（槽 2）的状态：位 1 为发送寄存器空。 */
constexpr std::uint8_t SERIAL_TRANSMIT_READY = 0x02;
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
constexpr std::uint8_t GROUP_SERIAL = 0xA;
constexpr std::uint8_t GROUP_AUX = 0xB;
constexpr std::uint8_t GROUP_RAM_CARD = 0xC;
constexpr std::uint8_t GROUP_DISK = 0xE;

/** CEC-2000 在 $C07x 里的三个寄存器：$C071 辅存体选择与模式，$C07E、$C07F 的 IOUDIS 与双倍高分辨率。 */
constexpr std::uint8_t REG_AUX_MAP = 0x71;
constexpr std::uint8_t REG_IOUDIS_OFF = 0x7E;
constexpr std::uint8_t REG_IOUDIS_ON = 0x7F;

/** 把一个字节的位序翻转（位 0 与位 7 互换，依次类推）。 */
std::uint8_t reverseBits(std::uint8_t value) {
  std::uint8_t result = 0;
  for (int bit = 0; bit < 8; ++bit) {
    result = static_cast<std::uint8_t>((result << 1) | ((value >> bit) & 1U));
  }
  return result;
}

}  // namespace

CecBoard::CecBoard(std::vector<std::uint8_t> rom, const hw::Clock& clock, logic::hardware::KeyboardApple2& keyboard, logic::hardware::Disk2& disk, logic::hardware::Speaker1Bit& speaker, hw::TapeLine& tape,
                     hw::ParallelPort& parallel, hw::MasterTime cpuTicksPerCycle, CecModel model)
    : clock_(clock),
      keyboard_(keyboard),
      disk_(disk),
      speaker_(speaker),
      tape_(tape),
      printerCard_(parallel),
      cpuTicksPerCycle_(cpuTicksPerCycle),
      rom_(std::move(rom)),
      ram_(RAM_SIZE, 0),
      languageCard_(LANGUAGE_CARD_SIZE, 0),
      aux_(model == CecModel::Cec2000 ? AUX_SIZE : 0, 0),
      auxLanguageCard_(model == CecModel::Cec2000 ? LANGUAGE_CARD_SIZE : 0, 0),
      model_(model) {
  if (rom_.size() != ROM_SIZE && rom_.size() != ROM_SIZE + LIBRARY_SIZE) {
    throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "cec 的 ROM 必须是 " + std::to_string(ROM_SIZE) + " 或 " + std::to_string(ROM_SIZE + LIBRARY_SIZE) + " 字节，收到 " + std::to_string(rom_.size()) + " 字节");
  }
}

void CecBoard::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("CECB"));
  out.u8(static_cast<std::uint8_t>(model_));
  out.block(ram_);
  out.block(languageCard_);
  out.block(aux_);
  out.block(auxLanguageCard_);
  out.boolean(switches_.text);
  out.boolean(switches_.mixed);
  out.boolean(switches_.page2);
  out.boolean(switches_.hires);
  out.boolean(switches_.store80);
  out.boolean(switches_.ramRead);
  out.boolean(switches_.ramWrite);
  out.boolean(switches_.internalRom);
  out.boolean(switches_.altZeroPage);
  out.boolean(switches_.slotThreeRom);
  out.boolean(switches_.column80);
  out.boolean(switches_.altCharset);
  out.boolean(switches_.lcReadRam);
  out.boolean(switches_.lcWriteRam);
  out.boolean(switches_.lcBank2);
  for (const bool annunciator : switches_.annunciators) out.boolean(annunciator);
  out.boolean(switches_.doubleHires);
  out.boolean(switches_.ioUdis);
  out.u8(switches_.aux);
  out.u8(switches_.auxMap);
  out.boolean(tapeOutput_);
  out.boolean(colorSwitch_);
  out.boolean(button0_);
  out.boolean(button1_);
  out.boolean(button2_);
  out.bytes(paddleValues_);
  out.i64(paddleTrigger_);
}

void CecBoard::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("CECB"));
  if (in.u8() != static_cast<std::uint8_t>(model_)) throw hw::StateReader::corrupt("主板型号与存档不同");
  in.fillBlock(ram_);
  in.fillBlock(languageCard_);
  in.fillBlock(aux_);
  in.fillBlock(auxLanguageCard_);
  switches_.text = in.boolean();
  switches_.mixed = in.boolean();
  switches_.page2 = in.boolean();
  switches_.hires = in.boolean();
  switches_.store80 = in.boolean();
  switches_.ramRead = in.boolean();
  switches_.ramWrite = in.boolean();
  switches_.internalRom = in.boolean();
  switches_.altZeroPage = in.boolean();
  switches_.slotThreeRom = in.boolean();
  switches_.column80 = in.boolean();
  switches_.altCharset = in.boolean();
  switches_.lcReadRam = in.boolean();
  switches_.lcWriteRam = in.boolean();
  switches_.lcBank2 = in.boolean();
  for (bool& annunciator : switches_.annunciators) annunciator = in.boolean();
  switches_.doubleHires = in.boolean();
  switches_.ioUdis = in.boolean();
  switches_.aux = in.u8();
  switches_.auxMap = in.u8();
  tapeOutput_ = in.boolean();
  colorSwitch_ = in.boolean();
  button0_ = in.boolean();
  button1_ = in.boolean();
  button2_ = in.boolean();
  in.bytes(paddleValues_);
  paddleTrigger_ = in.i64();
}

void CecBoard::reset(bool power) {
  if (power) {
    // 真机的 DRAM 上电不归零：填入固定种子的伪随机值（ROM 开机会自己清屏画封面）。
    const std::uint32_t state = fillDramPowerUp(ram_, 0x7A9E31C5U);
    const std::uint32_t next = fillDramPowerUp(languageCard_, state);
    if (hasAuxiliaryRam()) fillDramPowerUp(auxLanguageCard_, fillDramPowerUp(aux_, next));
  }
  switches_ = Switches{};
  tapeOutput_ = false;
  paddleTrigger_ = -1'000'000'000;
  if (power) printerCard_.powerOn();
}

// ---------------------------------------------------------------- 译码

CecBoard::Location CecBoard::auxLocation(std::uint16_t address) const {
  const std::size_t bank = auxBank();
  if (bank >= AUX_BANK_COUNT) return {Location::Kind::None, 0};
  return {Location::Kind::AuxRam, bank * AUX_BANK_SIZE + address};
}

CecBoard::Location CecBoard::locateMemoryIie(std::uint16_t address, bool write) const {
  bool useAux = write ? switches_.ramWrite : switches_.ramRead;
  if (address < 0x0200) {
    useAux = switches_.altZeroPage;
  } else if (switches_.store80 && address >= 0x0400 && address < 0x0800) {
    useAux = switches_.page2;
  } else if (switches_.store80 && address >= 0x2000 && address < 0x4000) {
    useAux = switches_.page2 && switches_.hires;
  }
  if (useAux) return auxLocation(address);
  return {Location::Kind::Ram, address};
}

CecBoard::Location CecBoard::locateMemoryCec(std::uint16_t address) const {
  using Kind = Location::Kind;
  if (address < EXTENSION_FIRST) return {Kind::Ram, address};
  if (address < WINDOW_FIRST) {
    if (!switches_.ramRead) return {Kind::Ram, address};
    // 汉字字库：接了 U33、U34 时按 $C0B0 的低 4 位选页读芯片，没有接时读内置字库。
    if (rom_.size() == ROM_SIZE) return {Kind::Font, builtinFontOffset(address)};
    return {Kind::Rom, libraryOffset(address)};
  }
  if (!switches_.ramRead) return {Kind::Ram, address};
  const std::size_t base = (switches_.aux & AUX_SELECT_LOGO) != 0 ? U7_LOW : U35_LOW;
  return {Kind::Rom, base + (address - WINDOW_FIRST)};
}

CecBoard::Location CecBoard::locateRead(std::uint16_t address) const {
  using Kind = Location::Kind;
  const bool iie = iieMode();
  if (address < IO_FIRST) return iie ? locateMemoryIie(address, false) : locateMemoryCec(address);
  if (address < SLOT_ROM_FIRST) return {Kind::Register, static_cast<std::size_t>(address - IO_FIRST)};
  if (address < HIGH_FIRST) {
    // 打印机接口卡的状态寄存器在槽 1 的 ROM 空间里，内部 ROM 开关为 1 时读不到。
    if (!switches_.internalRom && PrinterCard::ownsStatus(address)) return {Kind::Register, static_cast<std::size_t>(address - IO_FIRST)};
    // CEC-I 的 ROM 里没有卡的驱动，用重写的；CEC-E 与 CEC-2000 的 ROM 自带卡的真驱动（$C100 页与 $C800-$CFFF），直接读 ROM。
    if (model_ == CecModel::CecI && !switches_.internalRom && PrinterCard::ownsRom(address)) return {Kind::PrinterRom, static_cast<std::size_t>(address - PrinterCard::ROM_FIRST)};
    const bool internal = switches_.internalRom || (address >= SLOT_THREE_FIRST && address <= SLOT_THREE_LAST && !switches_.slotThreeRom);
    return {Kind::Rom, (internal ? U7_HIGH : U35_HIGH) + (address - IO_FIRST)};
  }
  // 汉卡驱动 $D000-$FFFF 的读时优先于主板自己的语言卡与 ROM。
  if (ramCard_ != nullptr && ramCard_->drivesWindow()) return {Kind::RamCard, ramCard_->offset(address)};
  // 语言卡读 RAM 时，辅助零页开关把这段空间切到辅存：CEC 模式是辅存里的汉字程序 ROM，IIe 兼容模式是辅存的语言卡存储；读 ROM 时不起作用。
  if (switches_.lcReadRam) {
    if (switches_.altZeroPage) return iie ? Location{Kind::AuxLanguageCard, languageCardOffset(address)} : Location{Kind::Rom, U35_HIGH + (address - IO_FIRST)};
    return {Kind::LanguageCard, languageCardOffset(address)};
  }
  return {Kind::Rom, U7_HIGH + (address - IO_FIRST)};
}

std::size_t CecBoard::libraryOffset(std::uint16_t address) const {
  // 每个字模 32 字节由两片芯片交替给出：偏移除 2 是芯片地址，低位选 U33（偶）或 U34（奇）。
  const std::size_t inBank = static_cast<std::size_t>(switches_.aux & LIBRARY_BANK_MASK) * LIBRARY_BANK_SIZE + (address - EXTENSION_FIRST);
  return ROM_SIZE + (inBank & 1U) * LIBRARY_CHIP_SIZE + (inBank >> 1);
}

std::size_t CecBoard::builtinFontOffset(std::uint16_t address) const {
  return static_cast<std::size_t>(switches_.aux & LIBRARY_BANK_MASK) * LIBRARY_BANK_SIZE + (address - EXTENSION_FIRST);
}

std::size_t CecBoard::languageCardOffset(std::uint16_t address) const {
  if (address < 0xE000) return (switches_.lcBank2 ? 0x1000U : 0U) + (address - HIGH_FIRST);
  return 0x2000U + (address - 0xE000U);
}

// ---------------------------------------------------------------- 总线

hw::BusRead CecBoard::read(std::uint16_t address) {
  const Location where = locateRead(address);
  switch (where.kind) {
    case Location::Kind::Ram:
      return hw::driveBus(ram_[where.offset]);
    case Location::Kind::LanguageCard:
      return hw::driveBus(languageCard_[where.offset]);
    case Location::Kind::AuxRam:
      return hw::driveBus(aux_[where.offset]);
    case Location::Kind::AuxLanguageCard:
      return hw::driveBus(auxLanguageCard_[where.offset]);
    case Location::Kind::RamCard:
      return hw::driveBus(ramCard_->memory()[where.offset]);
    case Location::Kind::Rom:
      // 字库芯片里的字节与 CPU 读到的位序相反。
      return hw::driveBus(where.offset >= ROM_SIZE ? reverseBits(rom_[where.offset]) : rom_[where.offset]);
    case Location::Kind::Register:
      if (where.offset >= 0x100) return hw::driveBus(printerCard_.status(static_cast<std::uint8_t>(where.offset & 0x0FU)));
      return readIo(static_cast<std::uint8_t>(where.offset), true);
    case Location::Kind::Font:
      return hw::driveBus(cec_font::HANZI_FONT[where.offset]);
    case Location::Kind::PrinterRom:
      return hw::driveBus(printerCard_.romByte(where.offset));
    case Location::Kind::None:
      break;
  }
  return hw::releaseBus();
}

hw::BusRead CecBoard::peek(std::uint16_t address) {
  const Location where = locateRead(address);
  if (where.kind == Location::Kind::Register && where.offset < 0x100) return readIo(static_cast<std::uint8_t>(where.offset), false);
  return read(address);
}

void CecBoard::write(std::uint16_t address, std::uint8_t value) {
  if (address < IO_FIRST) {
    if (iieMode()) {
      const Location where = locateMemoryIie(address, true);
      if (where.kind == Location::Kind::Ram) ram_[where.offset] = value;
      else if (where.kind == Location::Kind::AuxRam) aux_[where.offset] = value;
      return;
    }
    // 辅存写开关为 1 时，$4000-$BFFF 的写进了辅存里的 ROM，丢弃。
    if (switches_.ramWrite && address >= EXTENSION_FIRST) return;
    ram_[address] = value;
    return;
  }
  if (address < SLOT_ROM_FIRST) {
    writeIo(static_cast<std::uint8_t>(address - IO_FIRST), value);
    return;
  }
  if (address < HIGH_FIRST) {
    // 槽 1 的 Z80 卡：写 $C100-$C1FF 翻转活动 CPU；其余槽 ROM 区的写忽略。
    if (z80Card_ != nullptr && address <= 0xC1FF) z80Card_->toggle();
    return;
  }
  // 汉卡写允许打开时接收这段空间的写。
  if (ramCard_ != nullptr && ramCard_->writesRam()) ramCard_->write(address, value);
  // 辅助零页开关为 1 时，CEC 模式下这段空间是辅存里的 ROM，写不进去；IIe 兼容模式下写辅存的语言卡存储。
  if (!switches_.lcWriteRam) return;
  if (iieMode()) {
    (switches_.altZeroPage ? auxLanguageCard_ : languageCard_)[languageCardOffset(address)] = value;
  } else if (!switches_.altZeroPage) {
    languageCard_[languageCardOffset(address)] = value;
  }
}

// ---------------------------------------------------------------- $C000-$C0FF

bool CecBoard::statusFlag(std::uint8_t reg) const {
  switch (reg & 0x0FU) {
    case 0x1:
      return switches_.lcBank2;
    case 0x2:
      return switches_.lcReadRam;
    case 0x3:
      return switches_.ramRead;
    case 0x4:
      return switches_.ramWrite;
    case 0x5:
      return switches_.internalRom;
    case 0x6:
      return switches_.altZeroPage;
    case 0x7:
      return switches_.slotThreeRom;
    case 0x8:
      return switches_.store80;
    case 0x9:
      return video_ != nullptr && !video_->inVerticalBlank();
    case 0xA:
      return switches_.text;
    case 0xB:
      return switches_.mixed;
    case 0xC:
      return switches_.page2;
    case 0xD:
      return switches_.hires;
    case 0xE:
      return switches_.altCharset;
    case 0xF:
      return switches_.column80;
    default:
      return false;
  }
}

bool CecBoard::paddleTiming(unsigned paddle) const {
  const hw::MasterTime limit = (PADDLE_BASE_CYCLES + PADDLE_CYCLES_PER_COUNT * paddleValues_[paddle]) * cpuTicksPerCycle_;
  return clock_.now() - paddleTrigger_ < limit;
}

hw::BusRead CecBoard::readIo(std::uint8_t reg, bool side) {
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
      return hw::releaseBus();
    case GROUP_SPEAKER:
      if (side) speaker_.toggle(clock_.now());
      return hw::releaseBus();
    case GROUP_VIDEO:
      if (side) accessVideoSwitch(reg);
      return hw::releaseBus();
    case GROUP_INPUT: {
      switch (reg & 0x07U) {
        case 0x0:
          return hw::driveBus(side && tape_.level() ? 0x80 : 0x00);
        case 0x1:
          return hw::driveBus((button0_ || keyboard_.openApple()) ? 0x80 : 0x00);
        case 0x2:
          return hw::driveBus((button1_ || keyboard_.solidApple()) ? 0x80 : 0x00);
        case 0x3:
          return hw::driveBus((button2_ || keyboard_.westernKeyDown()) ? 0x80 : 0x00);
        default:
          return hw::driveBus(paddleTiming((reg & 0x07U) - 4U) ? 0x80 : 0x00);
      }
    }
    case GROUP_PADDLE_TRIGGER:
      if (hasAuxiliaryRam()) {
        if (reg == REG_AUX_MAP) return hw::driveBus(switches_.auxMap);
        if (reg == REG_IOUDIS_OFF) return hw::driveBus(switches_.ioUdis ? 0x80 : 0x00);
        if (reg == REG_IOUDIS_ON) return hw::driveBus(switches_.doubleHires ? 0x80 : 0x00);
      }
      if (side) paddleTrigger_ = clock_.now();
      return hw::releaseBus();
    case GROUP_LANGUAGE_CARD:
      if (side) accessLanguageCard(reg);
      return hw::releaseBus();
    case GROUP_RAM_CARD:
      if (side && ramCard_ != nullptr && ramCard_->ownsRegister(reg)) ramCard_->access(reg);
      return hw::releaseBus();
    case GROUP_SERIAL:
      if (reg == 0xAE) return hw::driveBus(SERIAL_TRANSMIT_READY);
      if (reg == 0xAF) return hw::driveBus(0);
      return hw::releaseBus();
    case GROUP_DISK: {
      if (!side) return hw::releaseBus();
      const std::optional<std::uint8_t> value = disk_.read(reg & 0x0FU);
      return value.has_value() ? hw::driveBus(*value) : hw::releaseBus();
    }
    default:
      return hw::releaseBus();
  }
}

void CecBoard::writeIo(std::uint8_t reg, std::uint8_t value) {
  const std::uint8_t group = reg >> 4;
  switch (group) {
    case GROUP_KEYBOARD:
      writeSwitch(reg);
      break;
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
      if (hasAuxiliaryRam() && reg == REG_AUX_MAP) {
        switches_.auxMap = value;
      } else if (hasAuxiliaryRam() && (reg == REG_IOUDIS_OFF || reg == REG_IOUDIS_ON)) {
        switches_.ioUdis = reg == REG_IOUDIS_ON;
      } else {
        paddleTrigger_ = clock_.now();
      }
      break;
    case GROUP_LANGUAGE_CARD:
      accessLanguageCard(reg);
      break;
    case GROUP_RAM_CARD:
      if (ramCard_ != nullptr && ramCard_->ownsRegister(reg)) ramCard_->access(reg);
      break;
    case GROUP_AUX:
      if (reg == 0xB0) switches_.aux = value;
      break;
    case GROUP_PRINTER:
      // 打印机接口卡的数据寄存器：写入的同时产生选通脉冲。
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

void CecBoard::writeSwitch(std::uint8_t reg) {
  const bool on = (reg & 1U) != 0;
  switch ((reg & 0x0FU) >> 1) {
    case 0:
      switches_.store80 = on;
      break;
    case 1:
      switches_.ramRead = on;
      break;
    case 2:
      switches_.ramWrite = on;
      break;
    case 3:
      switches_.internalRom = on;
      break;
    case 4:
      switches_.altZeroPage = on;
      break;
    case 5:
      switches_.slotThreeRom = on;
      break;
    case 6:
      switches_.column80 = on;
      break;
    default:
      switches_.altCharset = on;
      break;
  }
}

void CecBoard::accessVideoSwitch(std::uint8_t reg) {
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
    default: {
      // $C058-$C05F 四个信号输出；CEC-2000 的 $C05E、$C05F 同时是双倍高分辨率开关，不受 IOUDIS 影响。
      const unsigned index = ((reg & 0x0FU) >> 1) - 4U;
      if (index == 3 && hasAuxiliaryRam()) switches_.doubleHires = !on;
      if (!(hasAuxiliaryRam() && switches_.ioUdis)) switches_.annunciators[index] = on;
      break;
    }
  }
}

void CecBoard::accessLanguageCard(std::uint8_t reg) {
  const bool odd = (reg & 1U) != 0;
  switches_.lcBank2 = (reg & 0x08U) == 0;
  // A1A0 为 00 与 11 读 RAM，01 与 10 读 ROM。
  const unsigned mode = reg & 3U;
  switches_.lcReadRam = mode == 0 || mode == 3;
  // 写允许就是地址位 0：奇数地址允许写 RAM，偶数地址禁止。
  switches_.lcWriteRam = odd;
}

// ---------------------------------------------------------------- 视频与手柄

logic::hardware::Apple2VideoMode CecBoard::videoMode() const {
  logic::hardware::Apple2VideoMode mode;
  mode.text = switches_.text;
  mode.mixed = switches_.mixed;
  // 80 列存储开关为 1 时第 2 页开关只选存储、不切显示页（只有 CEC-2000 有）。
  mode.page2 = switches_.page2 && !(hasAuxiliaryRam() && switches_.store80);
  mode.hires = switches_.hires;
  mode.colorEnabled = colorSwitch_ && (switches_.aux & AUX_COLOR_ENABLE) != 0;
  mode.column80 = hasAuxiliaryRam() && switches_.column80;
  mode.doubleHires = hasAuxiliaryRam() && switches_.doubleHires;
  return mode;
}

std::uint8_t CecBoard::readVideoAuxByte(std::uint16_t address) const {
  const std::size_t bank = auxBank();
  if (!hasAuxiliaryRam() || bank >= AUX_BANK_COUNT) return 0;
  return aux_[bank * AUX_BANK_SIZE + address];
}

void CecBoard::setPaddles(std::uint8_t buttons) {
  button0_ = (buttons & hw::pad_button::A) != 0;
  button1_ = (buttons & hw::pad_button::B) != 0;
  button2_ = (buttons & (hw::pad_button::SELECT | hw::pad_button::START)) != 0;
  const auto axis = [buttons](std::uint8_t low, std::uint8_t high) { return (buttons & low) != 0 ? PADDLE_LOW : ((buttons & high) != 0 ? PADDLE_HIGH : PADDLE_CENTER); };
  paddleValues_[0] = axis(hw::pad_button::LEFT, hw::pad_button::RIGHT);
  paddleValues_[1] = axis(hw::pad_button::UP, hw::pad_button::DOWN);
}

}  // namespace ember::bootstrap
