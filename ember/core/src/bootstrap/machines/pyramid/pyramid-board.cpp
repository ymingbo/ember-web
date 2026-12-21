/*
 * ------------------------------------------------------------------------
 * 名称：pyramid-board.cpp
 * 说明：金字塔学习机主板的实现：CPU 与 PPU 两侧的存储译码、寄存器、程序窗口。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/pyramid/pyramid-board.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/hash/crc32.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

constexpr std::uint16_t REGISTER_FIRST = 0x4100;
constexpr std::uint16_t REGISTER_LAST = 0x5FFF;
constexpr std::uint16_t REGISTER_TAPE_OUTPUT = 0x5100;
constexpr std::uint16_t REGISTER_STATUS = 0x5500;
constexpr std::uint16_t REGISTER_TAPE_INPUT_586 = 0x5300;
/** 软驱控制器占 $5600-$56FF，低 4 位是寄存器号。 */
constexpr std::uint16_t DISK_FIRST = 0x5600;
constexpr std::uint16_t DISK_LAST = 0x56FF;
constexpr std::uint16_t DISK_REGISTER_MASK = 0x000F;
constexpr std::uint16_t WORK_RAM_FIRST = 0x6000;
constexpr std::uint16_t WINDOW_FIRST = 0x8000;
constexpr std::uint16_t PAGE_MASK = 0x1FFF;
/** $5500 读出的固定值，位 2 另外叠加磁带的输入线。 */
constexpr std::uint8_t STATUS_BASE = 0x10;
constexpr std::uint8_t STATUS_TAPE_BIT = 0x04;
/**
 * $5100 写入的位 1 是打印机的选通线；
 * 打印机的数据在 $5200（reg2）；586 的打印机就绪读 $5300 的位 0。
 */
constexpr std::uint8_t PRINTER_STROBE_BIT = 0x02;
constexpr std::size_t PRINTER_DATA_REGISTER = 2;
constexpr std::uint8_t PRINTER_READY_BIT_586 = 0x01;
/** $5100 写入里磁带输出的位：PEC-9588 是位 0，PEC-586 与 PEC-686F 是位 2。 */
constexpr std::uint8_t TAPE_OUTPUT_BIT_9588 = 0x01;
constexpr std::uint8_t TAPE_OUTPUT_BIT_586 = 0x04;
/** reg0 的位 7：汉字模式；位 4：586 的整块 32K 选择；位 4-6：窗口选择。 */
constexpr std::uint8_t TEXT_MODE_BIT = 0x80;
constexpr std::uint8_t WHOLE_BANK_BIT = 0x10;
constexpr std::uint8_t SELECT_MASK = 0x70;
/** 586 启动映像：从每个 16K 块末尾取的两段 1K 的块内偏移，以及第一个块（块 16，即 ROM 的后半）。 */
constexpr std::size_t BOOT_CHUNK_SIZE = 1024;
constexpr std::size_t BOOT_FIRST_BLOCK = 16;
constexpr std::size_t BOOT_BLOCK_COUNT = 16;
constexpr std::size_t BLOCK_SIZE = 16 * 1024;
constexpr std::size_t BOOT_CHUNK_A = 0x1C00;
constexpr std::size_t BOOT_CHUNK_B = 0x3C00;
/** PEC-9588 系统汉字卡 ROM 的 CRC-32。 */
constexpr std::uint32_t SYSTEM_CARD_CRC = 0x8E6B53DAU;
/** reg0 选槽：位 4 为 1 时，位 6-5 为 1 是槽 2、2 是槽 3。 */
constexpr unsigned SLOT_PICK_SHIFT = 5;
constexpr unsigned SLOT_PICK_MASK = 0x03;
/** 保护芯片占 $5000-$5FFF：读出值的位 5、3、2-0 是芯片驱动的。 */
constexpr std::uint16_t CHIP_FIRST = 0x5000;
constexpr std::uint8_t CHIP_DRIVEN_MASK = 0x2F;
constexpr std::uint8_t CHIP_BIT_3 = 0x08;
constexpr std::uint8_t CHIP_BIT_5 = 0x20;
constexpr std::size_t CHIP_WRITE_REGISTER = 4;
constexpr std::size_t CHIP_REARM_REGISTER = 7;

/** 把卡文件补 $FF 到 32K 的整数倍。 */
std::vector<std::uint8_t> paddedCard(std::vector<std::uint8_t> rom) {
  rom.resize((rom.size() + PyramidBoard::CARD_BANK_SIZE - 1) / PyramidBoard::CARD_BANK_SIZE * PyramidBoard::CARD_BANK_SIZE, 0xFF);
  return rom;
}

}  /* namespace */

PyramidBoard::PyramidBoard(Model model, std::vector<std::uint8_t> rom, hw::TapeLine& tape, hw::ParallelPort* printer, logic::hardware::Disk2* disk2, const hw::SlotCardConfig& cards)
    : model_(model), tape_(tape), printer_(printer), disk2_(disk2), cardSource_(cards.source), rom_(std::move(rom)), workRam_(WORK_RAM_SIZE, 0), characterRam_(CHARACTER_RAM_SIZE, 0) {
  /* PEC-9388 的主卡是 256KB：高半部分是低半部分的镜像，等同按 ROM 大小回绕。 */
  if (model_ == Model::Pec9388 && rom_.size() == ROM_SIZE / 2) {
    rom_.resize(ROM_SIZE);
    std::copy_n(rom_.begin(), ROM_SIZE / 2, rom_.begin() + static_cast<std::ptrdiff_t>(ROM_SIZE / 2));
  }
  if (rom_.size() != ROM_SIZE) {
    throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "金字塔学习机的 ROM 必须是 " + std::to_string(ROM_SIZE) + " 字节，收到 " + std::to_string(rom_.size()) + " 字节");
  }
  systemCard_ = model_ == Model::Pec9588 && shared::crc32(rom_) == SYSTEM_CARD_CRC;
  if (hasSlots()) {
    for (const hw::SlotCard& card : cards.cards) {
      if (card.card != hw::CARD_ROM || card.slot < 2 || card.slot > 1 + SLOT_COUNT) continue;
      if (card.rom.empty() || card.rom.size() > CARD_MAX_SIZE) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "槽 " + std::to_string(card.slot) + " 的 ROM 卡不合格：" + card.file);
      SlotRom& slot = slots_[card.slot - 2];
      slot.present = true;
      slot.file = card.file;
      slot.crc = shared::crc32(card.rom);
      slot.rom = paddedCard(card.rom);
    }
  }
  buildBootImage();
  reset(true);
}

void PyramidBoard::buildBootImage() {
  for (std::size_t index = 0; index < BOOT_BLOCK_COUNT; ++index) {
    const std::size_t blockStart = (BOOT_FIRST_BLOCK + index) * BLOCK_SIZE;
    std::copy_n(rom_.begin() + static_cast<std::ptrdiff_t>(blockStart + BOOT_CHUNK_A), BOOT_CHUNK_SIZE, bootImage_.begin() + static_cast<std::ptrdiff_t>(index * 2 * BOOT_CHUNK_SIZE));
    std::copy_n(rom_.begin() + static_cast<std::ptrdiff_t>(blockStart + BOOT_CHUNK_B), BOOT_CHUNK_SIZE, bootImage_.begin() + static_cast<std::ptrdiff_t>((index * 2 + 1) * BOOT_CHUNK_SIZE));
  }
}

void PyramidBoard::reset(bool power) {
  if (power) {
    std::fill(workRam_.begin(), workRam_.end(), std::uint8_t{0});
    std::fill(characterRam_.begin(), characterRam_.end(), std::uint8_t{0});
    nametable_.fill(0);
    chipStep_ = 0;
    chipAnswer_ = 0;
    chipBit3_ = true;
    chipBit5_ = true;
  }
  /* PEC-9388 的复位不把插着的卡选回主板：卡显示标题后等待，选槽的 reg0 保留。 */
  const std::uint8_t keep = !power && model_ == Model::Pec9388 && cardActive_ ? registers_[0] : std::uint8_t{0};
  registers_.fill(0);
  registers_[0] = keep;
  text_.reset();
  if (keep != 0) {
    applyRegisters();
    return;
  }
  cardActive_ = false;
  if (model_ == Model::Pec9588) {
    setRomBlock(0, 0);
    setRomBlock(2, 31);
  } else {
    for (std::size_t window = 0; window < WINDOW_COUNT; ++window) setBootPage(window);
  }
}

/* ---------------------------------------------------------------- 存档 */

void PyramidBoard::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("PYRB"));
  out.block(workRam_);
  out.block(characterRam_);
  out.bytes(nametable_);
  out.bytes(registers_);
  if (hasSlots()) {
    for (const SlotRom& slot : slots_) {
      out.boolean(slot.present);
      out.text(slot.file);
      out.u32(slot.crc);
    }
    out.u8(chipStep_);
    out.u8(chipAnswer_);
    out.boolean(chipBit3_);
    out.boolean(chipBit5_);
  }
  for (const WindowPage& page : windows_) {
    out.boolean(page.bootImage);
    out.u64(page.offset);
    out.u8(static_cast<std::uint8_t>(page.card + 1));
    out.boolean(page.open);
  }
  text_.saveState(out);
}

void PyramidBoard::restoreSlot(std::size_t index, bool present, const std::string& file, std::uint32_t crc) {
  SlotRom& slot = slots_[index];
  if (slot.present == present && slot.file == file && slot.crc == crc) return;
  if (!present) {
    slot = SlotRom{};
    return;
  }
  const std::string where = "槽 " + std::to_string(index + 2) + " 的 ROM 卡 " + file;
  if (cardSource_ == nullptr) throw hw::StateReader::corrupt(where + " 与当前不同，且没有卡目录可读");
  const std::optional<std::vector<std::uint8_t>> loaded = cardSource_->load(file);
  if (!loaded.has_value()) throw hw::StateReader::corrupt(where + " 不在卡目录里");
  if (loaded->empty() || loaded->size() > CARD_MAX_SIZE || shared::crc32(*loaded) != crc) throw hw::StateReader::corrupt(where + " 的内容与存档时不同");
  slot.present = true;
  slot.file = file;
  slot.crc = crc;
  slot.rom = paddedCard(*loaded);
}

void PyramidBoard::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("PYRB"));
  in.fillBlock(workRam_);
  in.fillBlock(characterRam_);
  in.bytes(nametable_);
  in.bytes(registers_);
  if (hasSlots()) {
    for (std::size_t index = 0; index < SLOT_COUNT; ++index) {
      const bool present = in.boolean();
      const std::string file = in.text();
      const std::uint32_t crc = in.u32();
      restoreSlot(index, present, file, crc);
    }
    chipStep_ = in.u8();
    chipAnswer_ = in.u8();
    chipBit3_ = in.boolean();
    chipBit5_ = in.boolean();
  }
  for (WindowPage& page : windows_) {
    page.bootImage = in.boolean();
    page.offset = static_cast<std::size_t>(in.u64());
    page.card = static_cast<int>(in.u8()) - 1;
    page.open = in.boolean();
    if (page.open) continue;
    if (page.card >= static_cast<int>(SLOT_COUNT)) throw hw::StateReader::corrupt("程序窗口指向的槽不存在");
    const std::size_t limit = page.card >= 0 ? slots_[static_cast<std::size_t>(page.card)].rom.size() : page.bootImage ? BOOT_IMAGE_SIZE : ROM_SIZE;
    if (limit < BANK_PAGE_SIZE || page.offset > limit - BANK_PAGE_SIZE) throw hw::StateReader::corrupt("程序窗口指向的页超出范围");
  }
  text_.loadState(in);
  cardActive_ = false;
  for (const WindowPage& page : windows_) cardActive_ = cardActive_ || page.card >= 0;
}

/* ---------------------------------------------------------------- 程序窗口 */

void PyramidBoard::setRomPage(std::size_t window, std::size_t page) { windows_[window] = WindowPage{false, (page % PAGE_COUNT) * BANK_PAGE_SIZE}; }

void PyramidBoard::setRomBlock(std::size_t first, std::size_t block) {
  setRomPage(first, block * 2);
  setRomPage(first + 1, block * 2 + 1);
}

void PyramidBoard::setBootPage(std::size_t window) { windows_[window] = WindowPage{true, window * BANK_PAGE_SIZE}; }

void PyramidBoard::applyRegisters() {
  const std::uint8_t control = registers_[0];
  text_.setBitmapMode((control & TEXT_MODE_BIT) != 0);
  cardActive_ = false;
  if (hasSlots() && (control & WHOLE_BANK_BIT) != 0) {
    const unsigned pick = (control >> SLOT_PICK_SHIFT) & SLOT_PICK_MASK;
    if (pick == 1 || pick == 2) {
      mapSlot(pick - 1, control & 0x07U);
      return;
    }
    /* 位 4 为 1 而没有选槽：PEC-9388 和 586 一样把整个窗口换成主板 ROM 的一个 32K 页；PEC-9588 不改变窗口。 */
  }
  if (model_ == Model::Pec9588) applyWindows9588();
  else applyWindows586();
}

void PyramidBoard::mapSlot(std::size_t index, std::size_t bank) {
  const SlotRom& slot = slots_[index];
  if (!slot.present) {
    for (WindowPage& page : windows_) page = WindowPage{false, 0, -1, true};
    return;
  }
  const std::size_t banks = slot.rom.size() / CARD_BANK_SIZE;
  /* 大小是 2 的幂的卡按大小回绕，其余的卡页号超出时读最后一页。 */
  const std::size_t chosen = (banks & (banks - 1)) == 0 ? (bank & (banks - 1)) : std::min(bank, banks - 1);
  for (std::size_t window = 0; window < WINDOW_COUNT; ++window) windows_[window] = WindowPage{false, chosen * CARD_BANK_SIZE + window * BANK_PAGE_SIZE, static_cast<int>(index), false};
  cardActive_ = true;
}

void PyramidBoard::chipWrite(std::uint8_t value) {
  const std::uint8_t bits = static_cast<std::uint8_t>((value >> 4) & 0x0D);
  const bool first = bits == 0x01;
  const bool second = bits == 0x0D;
  const bool third = bits == 0x08;
  if (chipStep_ == 3 && (value & 0xF0) == 0xC0) chipBit5_ = false;
  if ((registers_[0] & WHOLE_BANK_BIT) != 0) chipBit3_ = first;
  if (chipStep_ == 1 && second) {
    chipAnswer_ = 2;
    chipStep_ = 2;
  } else if (chipStep_ == 2) {
    chipAnswer_ = third ? 4 : 0;
    chipStep_ = third ? 3 : 0;
  } else {
    chipAnswer_ = first ? 1 : 0;
    chipStep_ = first ? 1 : 0;
  }
}

void PyramidBoard::applyWindows9588() {
  const std::uint8_t control = registers_[0];
  const std::size_t low = control & 0x0FU;
  switch (control & SELECT_MASK) {
    case 0x00:
      setRomBlock(0, low);
      setRomBlock(2, 31);
      break;
    case 0x20:
      setRomBlock(0, low | 0x10U);
      setRomBlock(2, 31);
      break;
    case 0x40:
      setRomBlock(0, low);
      setRomBlock(2, 30);
      break;
    case 0x60:
      setRomBlock(0, low | 0x10U);
      setRomBlock(2, control >= 0x6C ? 28 : 30);
      break;
    default:
      break;
  }
}

void PyramidBoard::applyWindows586() {
  const std::uint8_t control = registers_[0];
  if ((control & WHOLE_BANK_BIT) != 0) {
    const std::size_t bank = control & 0x07U;
    for (std::size_t window = 0; window < WINDOW_COUNT; ++window) setRomPage(window, bank * WINDOW_COUNT + window);
    return;
  }
  for (std::size_t window = 0; window < WINDOW_COUNT; ++window) setBootPage(window);
  const std::size_t low = control & 0x0FU;
  if ((control & SELECT_MASK) == 0x40) setRomPage(0, low | 0x20U);
  else if ((control & SELECT_MASK) == 0x60) setRomPage(0, low | 0x30U);
}

/* ---------------------------------------------------------------- 存储译码 */

PyramidBoard::CpuLocation PyramidBoard::locate(std::uint16_t address) const {
  using Kind = CpuLocation::Kind;
  if (address < REGISTER_FIRST) return {};
  if (address < WORK_RAM_FIRST) return address <= REGISTER_LAST ? CpuLocation{Kind::Register, address} : CpuLocation{};
  if (address < WINDOW_FIRST) return {Kind::WorkRam, static_cast<std::size_t>(address - WORK_RAM_FIRST)};
  const WindowPage& page = windows_[(address - WINDOW_FIRST) >> 13];
  if (page.open) return {Kind::OpenBus, 0, 0};
  const std::size_t offset = page.offset + (address & PAGE_MASK);
  if (page.card >= 0) return {Kind::SlotCard, offset, static_cast<unsigned>(page.card)};
  return {page.bootImage ? Kind::BootImage : Kind::Rom, offset, 0};
}

hw::BusRead PyramidBoard::readCpu(std::uint16_t address, bool sideEffects) {
  const CpuLocation where = locate(address);
  switch (where.kind) {
    case CpuLocation::Kind::Rom:
      return hw::driveBus(rom_[where.offset]);
    case CpuLocation::Kind::BootImage:
      return hw::driveBus(bootImage_[where.offset]);
    case CpuLocation::Kind::SlotCard:
      return hw::driveBus(slots_[where.card].rom[where.offset]);
    case CpuLocation::Kind::OpenBus:
      return hw::releaseBus();
    case CpuLocation::Kind::WorkRam:
      return hw::driveBus(workRam_[where.offset]);
    case CpuLocation::Kind::Register:
      if (disk2_ != nullptr && address >= DISK_FIRST && address <= DISK_LAST) {
        /* 调试读不碰软驱控制器：读它会改变读写状态、取走半字节。 */
        if (!sideEffects) return hw::releaseBus();
        const std::optional<std::uint8_t> value = disk2_->read(address & DISK_REGISTER_MASK);
        return value.has_value() ? hw::driveBus(*value) : hw::releaseBus();
      }
      if (model_ == Model::Pec9388) {
        /* 保护芯片占 $5000-$5FFF：驱动位 5、3 与 2-0，其余位是开放总线。 */
        if (address < CHIP_FIRST) return hw::releaseBus();
        const std::uint8_t level = static_cast<std::uint8_t>((chipBit5_ ? CHIP_BIT_5 : 0) | (chipBit3_ ? CHIP_BIT_3 : 0) | chipAnswer_);
        return hw::driveBus(level, CHIP_DRIVEN_MASK);
      }
      if (address == REGISTER_STATUS) {
        const bool tapeLevel = model_ == Model::Pec9588 && sideEffects && tape_.level();
        return hw::driveBus(static_cast<std::uint8_t>(STATUS_BASE | (tapeLevel ? STATUS_TAPE_BIT : 0)));
      }
      if (address == REGISTER_TAPE_INPUT_586 && model_ == Model::Pec586) {
        /* 只驱动位 2（磁带输入）与位 0（打印机就绪），其余位是开放总线。 */
        const bool tapeLevel = sideEffects && tape_.level();
        const std::uint8_t level = static_cast<std::uint8_t>((tapeLevel ? STATUS_TAPE_BIT : 0) | (printerReady() ? PRINTER_READY_BIT_586 : 0));
        return hw::driveBus(level, static_cast<std::uint8_t>(STATUS_TAPE_BIT | PRINTER_READY_BIT_586));
      }
      return hw::releaseBus();
    case CpuLocation::Kind::None:
      break;
  }
  return hw::releaseBus();
}

void PyramidBoard::writeCpu(std::uint16_t address, std::uint8_t value) {
  const CpuLocation where = locate(address);
  switch (where.kind) {
    case CpuLocation::Kind::WorkRam:
      workRam_[where.offset] = value;
      break;
    case CpuLocation::Kind::Register: {
      const bool strobeWasHigh = (registers_[(REGISTER_TAPE_OUTPUT >> 8) & 7U] & PRINTER_STROBE_BIT) != 0;
      registers_[(address >> 8) & 7U] = value;
      if (disk2_ != nullptr && address >= DISK_FIRST && address <= DISK_LAST) disk2_->write(address & DISK_REGISTER_MASK, value);
      if (address == REGISTER_TAPE_OUTPUT) {
        /* 磁带输出：9588 的卡带版与 586 在 $5100；9388 与系统汉字卡的磁带线在 $4016，不在这里。 */
        if (model_ != Model::Pec9388 && !systemCard_) tape_.drive((value & (model_ == Model::Pec9588 ? TAPE_OUTPUT_BIT_9588 : TAPE_OUTPUT_BIT_586)) != 0);
        /* 选通线从低变高时，打印机取走 $5200 里的数据。 */
        if (printer_ != nullptr && !strobeWasHigh && (value & PRINTER_STROBE_BIT) != 0) printer_->writeData(registers_[PRINTER_DATA_REGISTER]);
      }
      if (model_ == Model::Pec9388 && address >= CHIP_FIRST) {
        const std::size_t index = (address >> 8) & 7U;
        if (index == CHIP_WRITE_REGISTER) chipWrite(value);
        else if (index == CHIP_REARM_REGISTER) chipBit5_ = true;
      }
      applyRegisters();
      break;
    }
    case CpuLocation::Kind::Rom:
    case CpuLocation::Kind::BootImage:
    case CpuLocation::Kind::SlotCard:
    case CpuLocation::Kind::OpenBus:
    case CpuLocation::Kind::None:
      break;
  }
}

/* ---------------------------------------------------------------- PPU 侧 */

std::size_t PyramidBoard::nametableOffset(std::uint16_t address) const {
  const unsigned slot = (address >> 10) & 3U;
  const unsigned page = horizontalMirroring() ? (slot >> 1) : (slot & 1U);
  return static_cast<std::size_t>(page) * 1024U + (address & 0x3FFU);
}

std::size_t PyramidBoard::locateVideo(std::uint16_t address, bool& isPattern) const {
  const std::uint16_t masked = address & 0x3FFFU;
  isPattern = masked < 0x2000U;
  return isPattern ? static_cast<std::size_t>(masked) : nametableOffset(masked);
}

hw::BusRead PyramidBoard::VideoSide::read(std::uint16_t address) {
  const std::uint16_t masked = address & 0x3FFFU;
  board_.text_.onVideoAddress(masked);
  bool isPattern = false;
  const std::size_t offset = board_.locateVideo(board_.text_.remapVideoRead(masked), isPattern);
  return hw::driveBus(isPattern ? board_.characterRam_[offset] : board_.nametable_[offset]);
}

hw::BusRead PyramidBoard::VideoSide::peek(std::uint16_t address) {
  bool isPattern = false;
  const std::size_t offset = board_.locateVideo(address, isPattern);
  return hw::driveBus(isPattern ? board_.characterRam_[offset] : board_.nametable_[offset]);
}

void PyramidBoard::VideoSide::write(std::uint16_t address, std::uint8_t value) {
  bool isPattern = false;
  const std::size_t offset = board_.locateVideo(address, isPattern);
  if (isPattern) board_.characterRam_[offset] = value;
  else board_.nametable_[offset] = value;
}

/* ---------------------------------------------------------------- CPU 侧总线设备 */

hw::BusRead PyramidBoard::CpuSide::read(std::uint16_t address) { return board_.readCpu(address, true); }

hw::BusRead PyramidBoard::CpuSide::peek(std::uint16_t address) { return board_.readCpu(address, false); }

void PyramidBoard::CpuSide::write(std::uint16_t address, std::uint8_t value) { board_.writeCpu(address, value); }

}  /* namespace ember::bootstrap */
