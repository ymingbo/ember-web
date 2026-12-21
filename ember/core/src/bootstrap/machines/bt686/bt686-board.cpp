/*
 * ------------------------------------------------------------------------
 * 名称：bt686-board.cpp
 * 说明：八通 BT-686 主板的实现：CPU 与 PPU 两侧的存储译码、锁存器、页号、扩展槽、语音与打印的送字节。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/bt686/bt686-board.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/hash/crc32.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

constexpr std::uint16_t LATCH_FIRST = 0x4100;
constexpr std::uint16_t LATCH_LAST = 0x41FF;
constexpr std::uint16_t REGISTER_LAST = 0x5FFF;
constexpr std::uint16_t WORK_RAM_FIRST = 0x6000;
constexpr std::uint16_t WINDOW_FIRST = 0x8000;
constexpr std::uint16_t WINDOW_HIGH = 0xC000;
constexpr std::uint16_t FDC_WRITE_FIRST = 0x4200;
constexpr std::uint16_t FDC_READ_FIRST = 0x4300;
constexpr std::uint16_t PAGE_REGISTER = 0x4500;
constexpr std::uint16_t SPEECH_PORT = 0x4600;
constexpr std::uint16_t PRINTER_PORT = 0x4700;
constexpr std::uint8_t SPEECH_READY_BIT = 0x80;
/** 语音的采样率与每帧采样数：旧主板每帧 25ms，新主板 20ms。 */
constexpr unsigned SPEECH_SAMPLE_RATE = 8000;
constexpr unsigned SPEECH_FRAME_SAMPLES_OLDER = 200;
constexpr unsigned SPEECH_FRAME_SAMPLES_NEWER = 160;
/** 语音送法：还没决定、半字节、整字节。 */
constexpr std::uint8_t FORMAT_UNKNOWN = 0;
constexpr std::uint8_t FORMAT_HALF = 1;
constexpr std::uint8_t FORMAT_WHOLE = 2;
/** 整字节送法里文件头的结束字节、填充字节与连续多少个填充字节算一段的结束。 */
constexpr std::uint8_t HEADER_END = 0xFC;
constexpr std::uint8_t SPEECH_PAD = 0xFF;
constexpr std::uint8_t STOPS_TO_END = 4;
/** 半字节送法的复位码与结束码；一段开头出现它们不决定送法。 */
constexpr std::uint8_t SPEECH_RESET = 0x00;
constexpr std::uint8_t SPEECH_END = 0xDF;
constexpr std::uint8_t NIBBLE_TAG_MASK = 0xF0;
constexpr std::uint8_t NIBBLE_TAG = 0xC0;
constexpr std::uint8_t NIBBLE_MASK = 0x0F;
constexpr std::size_t HALF_PAGE = 0x4000;
constexpr unsigned LATCH_SLOT_TWO = 1;
constexpr unsigned LATCH_SLOT_THREE = 0;
constexpr unsigned LATCH_BUILT_IN_OFF = 10;

/** 卡补 $FF 到 2 的幂（不小于一个页）：页号低位就是卡的地址线。 */
std::vector<std::uint8_t> paddedCard(std::vector<std::uint8_t> rom) {
  std::size_t size = Bt686Board::BANK_PAGE_SIZE;
  while (size < rom.size()) size *= 2;
  rom.resize(size, 0xFF);
  return rom;
}

/** 内存卡上电时的内容：每次都一样的伪随机数（不是 0，也不是同一个值）。 */
void fillPowerOnNoise(std::vector<std::uint8_t>& ram) {
  std::uint32_t noise = 0x2545F491U;
  for (std::uint8_t& value : ram) {
    noise ^= noise << 13;
    noise ^= noise >> 17;
    noise ^= noise << 5;
    value = static_cast<std::uint8_t>(noise >> 24);
  }
}

}  /* namespace */

Bt686Board::Bt686Board(std::vector<std::uint8_t> rom, logic::hardware::FdcUpd765& fdc, logic::hardware::SpeechLpc& speech, hw::ParallelPort& printer, const hw::SlotCardConfig& cards)
    : fdc_(fdc), speech_(speech), printer_(printer), cardSource_(cards.source), workRam_(WORK_RAM_SIZE, 0), characterRam_(CHARACTER_RAM_SIZE, 0) {
  if (rom.size() != MASK_ROM_SIZE && rom.size() != MASK_ROM_SIZE + BUILT_IN_SYSTEM_SIZE) {
    throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "八通 BT-686 的 ROM 必须是 " + std::to_string(MASK_ROM_SIZE) + " 或 " + std::to_string(MASK_ROM_SIZE + BUILT_IN_SYSTEM_SIZE) + " 字节，收到 " + std::to_string(rom.size()) + " 字节");
  }
  if (rom.size() > MASK_ROM_SIZE) builtInSystem_.assign(rom.begin() + MASK_ROM_SIZE, rom.end());
  rom.resize(MASK_ROM_SIZE);
  rom_ = std::move(rom);
  board_ = shared::crc32(rom_) == OLDER_ROM_CRC ? Board::Older : Board::Newer;
  if (board_ == Board::Older && !builtInSystem_.empty()) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "旧主板的 ROM 没有内置系统，不能是 1MB");
  speech_.setTiming(SPEECH_SAMPLE_RATE, board_ == Board::Older ? SPEECH_FRAME_SAMPLES_OLDER : SPEECH_FRAME_SAMPLES_NEWER);
  for (const hw::SlotCard& card : cards.cards) {
    if (card.slot < 2 || card.slot > 1 + SLOT_COUNT) continue;
    Slot& slot = slots_[card.slot - 2];
    if (card.card == hw::CARD_MEMORY128) {
      slot.kind = Slot::Kind::Memory;
    } else if (card.card == hw::CARD_ROM) {
      if (card.rom.empty() || card.rom.size() > CARD_MAX_SIZE) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "槽 " + std::to_string(card.slot) + " 的 ROM 卡不合格：" + card.file);
      slot.kind = Slot::Kind::Rom;
      slot.file = card.file;
      slot.crc = shared::crc32(card.rom);
      slot.rom = paddedCard(card.rom);
    }
  }
  memoryCard_.assign(MEMORY_CARD_SIZE, 0);
  reset(true);
}

void Bt686Board::reset(bool power) {
  if (power) {
    std::fill(workRam_.begin(), workRam_.end(), std::uint8_t{0});
    std::fill(characterRam_.begin(), characterRam_.end(), std::uint8_t{0});
    nametable_.fill(0);
    fillPowerOnNoise(memoryCard_);
    band_ = 0;
  }
  latches_ = 0;
  latches2_ = 0;
  page_ = 0;
  printShift_ = 0;
  endSpeechPhrase();
}

/* ---------------------------------------------------------------- 存档 */

void Bt686Board::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("BT68"));
  out.block(workRam_);
  out.block(characterRam_);
  out.block(memoryCard_);
  out.bytes(nametable_);
  out.u8(latches_);
  out.u8(latches2_);
  out.u8(page_);
  out.u8(band_);
  out.u8(printShift_);
  out.u8(speechFormat_);
  out.boolean(speechInHeader_);
  out.u8(speechStops_);
  for (const Slot& slot : slots_) {
    out.u8(static_cast<std::uint8_t>(slot.kind));
    out.text(slot.file);
    out.u32(slot.crc);
  }
}

void Bt686Board::restoreSlot(std::size_t index, Slot::Kind kind, const std::string& file, std::uint32_t crc) {
  Slot& slot = slots_[index];
  if (slot.kind == kind && slot.file == file && slot.crc == crc) return;
  if (kind != Slot::Kind::Rom) {
    slot = Slot{};
    slot.kind = kind;
    return;
  }
  const std::string where = "槽 " + std::to_string(index + 2) + " 的 ROM 卡 " + file;
  if (cardSource_ == nullptr) throw hw::StateReader::corrupt(where + " 与当前不同，且没有卡目录可读");
  const std::optional<std::vector<std::uint8_t>> loaded = cardSource_->load(file);
  if (!loaded.has_value()) throw hw::StateReader::corrupt(where + " 不在卡目录里");
  if (loaded->empty() || loaded->size() > CARD_MAX_SIZE || shared::crc32(*loaded) != crc) throw hw::StateReader::corrupt(where + " 的内容与存档时不同");
  slot.kind = Slot::Kind::Rom;
  slot.file = file;
  slot.crc = crc;
  slot.rom = paddedCard(*loaded);
}

void Bt686Board::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("BT68"));
  in.fillBlock(workRam_);
  in.fillBlock(characterRam_);
  in.fillBlock(memoryCard_);
  in.bytes(nametable_);
  latches_ = in.u8();
  latches2_ = in.u8();
  page_ = in.u8();
  band_ = in.u8();
  printShift_ = in.u8();
  speechFormat_ = in.u8();
  speechInHeader_ = in.boolean();
  speechStops_ = in.u8();
  if (band_ > 3 || speechFormat_ > FORMAT_WHOLE) throw hw::StateReader::corrupt("八通主板的状态超出范围");
  for (std::size_t index = 0; index < SLOT_COUNT; ++index) {
    const std::uint8_t kind = in.u8();
    const std::string file = in.text();
    const std::uint32_t crc = in.u32();
    if (kind > static_cast<std::uint8_t>(Slot::Kind::Memory)) throw hw::StateReader::corrupt("槽里的卡种类超出范围");
    restoreSlot(index, static_cast<Slot::Kind>(kind), file, crc);
  }
}

/* ---------------------------------------------------------------- 程序窗口 */

int Bt686Board::windowSource() const {
  const bool two = latch(LATCH_SLOT_TWO);
  const bool three = latch(LATCH_SLOT_THREE);
  if (two && three) return -2;
  if (two) return 0;
  if (three) return 1;
  return -1;
}

std::size_t Bt686Board::cardPageOffset(const Slot& slot) const {
  const std::size_t pages = slot.rom.size() / BANK_PAGE_SIZE;
  return (page_ & (pages - 1)) * BANK_PAGE_SIZE;
}

std::size_t Bt686Board::memoryLowOffset() const {
  const std::size_t page = page_ & 0x0FU;
  return ((page & 0x03U) * BANK_PAGE_SIZE + ((page & 0x04U) != 0 ? HALF_PAGE : 0)) % MEMORY_CARD_SIZE;
}

std::size_t Bt686Board::memoryHighOffset() const {
  if (latch(5)) return MEMORY_CARD_SIZE - HALF_PAGE;
  const std::size_t page = page_ & 0x0FU;
  return (page * BANK_PAGE_SIZE + HALF_PAGE) % MEMORY_CARD_SIZE;
}

Bt686Board::CpuLocation Bt686Board::locate(std::uint16_t address) const {
  using Kind = CpuLocation::Kind;
  if (address < LATCH_FIRST) return {};
  if (address < WORK_RAM_FIRST) return address <= REGISTER_LAST ? CpuLocation{Kind::Register, address, 0} : CpuLocation{};
  if (address < WINDOW_FIRST) return {Kind::WorkRam, static_cast<std::size_t>(address - WORK_RAM_FIRST), 0};
  const std::size_t inPage = address - WINDOW_FIRST;
  const int source = windowSource();
  if (source == -2) return {Kind::OpenBus, 0, 0};
  if (source == -1) return {Kind::Rom, (page_ & 0x0FU) * BANK_PAGE_SIZE + inPage, 0};
  if (source == 0 && !builtInSystem_.empty() && !latch(LATCH_BUILT_IN_OFF)) return {Kind::BuiltInSystem, (page_ & 0x0FU) * BANK_PAGE_SIZE + inPage, 0};
  const Slot& slot = slots_[static_cast<std::size_t>(source)];
  if (slot.kind == Slot::Kind::Rom) return {Kind::SlotCard, cardPageOffset(slot) + inPage, static_cast<unsigned>(source)};
  if (slot.kind == Slot::Kind::Memory) return {Kind::MemoryCard, address < WINDOW_HIGH ? memoryLowOffset() + inPage : memoryHighOffset() + (address - WINDOW_HIGH), static_cast<unsigned>(source)};
  return {Kind::OpenBus, 0, 0};
}

/* ---------------------------------------------------------------- 寄存器 */

void Bt686Board::setLatch(std::uint16_t address) {
  const auto bit = static_cast<std::uint8_t>(1U << ((address >> 1) & 0x07U));
  const bool on = (address & 0x01U) != 0;
  if ((address & 0x10U) != 0) {
    latches2_ = on ? static_cast<std::uint8_t>(latches2_ | bit) : static_cast<std::uint8_t>(latches2_ & ~bit);
    return;
  }
  const std::uint8_t next = on ? static_cast<std::uint8_t>(latches_ | bit) : static_cast<std::uint8_t>(latches_ & ~bit);
  /* 锁存器 7 从 1 变 0：把移好的字节送给打印机。 */
  if ((latches_ & 0x80U) != 0 && (next & 0x80U) == 0) printer_.writeData(printShift_);
  latches_ = next;
}

void Bt686Board::endSpeechPhrase() {
  speechFormat_ = FORMAT_UNKNOWN;
  speechInHeader_ = true;
  speechStops_ = 0;
  speech_.reset(false);
}

/** 旧主板只收整字节；新主板按一段的第一次有效写决定送法：半字节（$Cx）还是整字节。 */
void Bt686Board::writeSpeech(std::uint8_t value) {
  if (speechFormat_ == FORMAT_UNKNOWN) {
    if (value == SPEECH_PAD || value == SPEECH_RESET || value == SPEECH_END) return;
    speechFormat_ = (value & NIBBLE_TAG_MASK) == NIBBLE_TAG && board_ != Board::Older ? FORMAT_HALF : FORMAT_WHOLE;
  }
  if (speechFormat_ == FORMAT_HALF) {
    if ((value & NIBBLE_TAG_MASK) == NIBBLE_TAG) speech_.writeNibble(value & NIBBLE_MASK);
    else if (value == SPEECH_RESET) endSpeechPhrase();
    return;
  }
  if (speechInHeader_) {
    if (value == HEADER_END) {
      speechInHeader_ = false;
      speechStops_ = 0;
    }
    return;
  }
  if (value == SPEECH_PAD) {
    if (++speechStops_ == STOPS_TO_END) {
      endSpeechPhrase();
      return;
    }
  } else {
    speechStops_ = 0;
  }
  speech_.write(0, value);
}

hw::BusRead Bt686Board::readCpu(std::uint16_t address, bool sideEffects) {
  const CpuLocation where = locate(address);
  switch (where.kind) {
    case CpuLocation::Kind::Rom:
      return hw::driveBus(rom_[where.offset]);
    case CpuLocation::Kind::BuiltInSystem:
      return hw::driveBus(builtInSystem_[where.offset]);
    case CpuLocation::Kind::SlotCard:
      return hw::driveBus(slots_[where.slot].rom[where.offset]);
    case CpuLocation::Kind::MemoryCard:
      return hw::driveBus(memoryCard_[where.offset]);
    case CpuLocation::Kind::WorkRam:
      return hw::driveBus(workRam_[where.offset]);
    case CpuLocation::Kind::Register:
      if (address <= LATCH_LAST) {
        if (sideEffects) setLatch(address);
        return hw::releaseBus();
      }
      if (address >= FDC_READ_FIRST && address < FDC_READ_FIRST + 8U) {
        const unsigned port = address & 0x07U;
        return hw::driveBus(sideEffects ? fdc_.readRegister(port) : fdc_.peekRegister(port));
      }
      if (address == SPEECH_PORT) return hw::driveBus(speech_.ready() ? SPEECH_READY_BIT : std::uint8_t{0});
      return hw::releaseBus();
    case CpuLocation::Kind::OpenBus:
    case CpuLocation::Kind::None:
      break;
  }
  return hw::releaseBus();
}

void Bt686Board::writeCpu(std::uint16_t address, std::uint8_t value) {
  /* 锁存器 4 为 1 时写 $8000-$FFFF 是把写入值装入页号，不写进窗口里的任何存储。 */
  if (address >= WINDOW_FIRST && latch(4)) {
    page_ = value;
    return;
  }
  const CpuLocation where = locate(address);
  switch (where.kind) {
    case CpuLocation::Kind::WorkRam:
      workRam_[where.offset] = value;
      break;
    case CpuLocation::Kind::Register:
      if (address <= LATCH_LAST) {
        setLatch(address);
      } else if (address >= FDC_WRITE_FIRST && address < FDC_WRITE_FIRST + 8U) {
        switch (address & 0x07U) {
          case 0: fdc_.writeRegister(7, value); break;
          case 1: fdc_.writeRegister(2, value); break;
          case 5: fdc_.writeRegister(5, value); break;
          default: break;
        }
      } else if (address == PAGE_REGISTER) {
        page_ = value;
      } else if (address == SPEECH_PORT) {
        writeSpeech(value);
      } else if (address == PRINTER_PORT) {
        printShift_ = static_cast<std::uint8_t>((printShift_ << 1) | (value >> 7));
      }
      break;
    case CpuLocation::Kind::MemoryCard:
      memoryCard_[where.offset] = value;
      break;
    case CpuLocation::Kind::Rom:
    case CpuLocation::Kind::BuiltInSystem:
    case CpuLocation::Kind::SlotCard:
    case CpuLocation::Kind::OpenBus:
    case CpuLocation::Kind::None:
      break;
  }
}

/* ---------------------------------------------------------------- PPU 侧 */

std::size_t Bt686Board::nametableOffset(std::uint16_t address) const {
  const unsigned slot = (address >> 10) & 3U;
  const unsigned page = horizontalMirroring() ? (slot >> 1) : (slot & 1U);
  return static_cast<std::size_t>(page) * 1024U + (address & 0x3FFU);
}

std::size_t Bt686Board::locateVideo(std::uint16_t address, bool& isPattern) const {
  const std::uint16_t masked = address & 0x3FFFU;
  isPattern = masked < 0x2000U;
  if (!isPattern) return nametableOffset(masked);
  const std::size_t page = masked < 0x1000U ? 0 : (banded() ? static_cast<std::size_t>(band_) * 2U + 1U : 1U);
  return page * 0x1000U + (masked & 0x0FFFU);
}

void Bt686Board::trackBand(std::uint16_t address) {
  if (banded() && address >= 0x2000U && address < 0x3000U && (address & 0x3FFU) < 0x3C0U) band_ = static_cast<std::uint8_t>((address >> 8) & 0x03U);
}

hw::BusRead Bt686Board::VideoSide::read(std::uint16_t address) {
  const std::uint16_t masked = address & 0x3FFFU;
  board_.trackBand(masked);
  bool isPattern = false;
  const std::size_t offset = board_.locateVideo(masked, isPattern);
  return hw::driveBus(isPattern ? board_.characterRam_[offset] : board_.nametable_[offset]);
}

hw::BusRead Bt686Board::VideoSide::peek(std::uint16_t address) {
  bool isPattern = false;
  const std::size_t offset = board_.locateVideo(address, isPattern);
  return hw::driveBus(isPattern ? board_.characterRam_[offset] : board_.nametable_[offset]);
}

void Bt686Board::VideoSide::write(std::uint16_t address, std::uint8_t value) {
  const std::uint16_t masked = address & 0x3FFFU;
  board_.trackBand(masked);
  bool isPattern = false;
  const std::size_t offset = board_.locateVideo(masked, isPattern);
  if (isPattern) board_.characterRam_[offset] = value;
  else board_.nametable_[offset] = value;
}

/* ---------------------------------------------------------------- CPU 侧总线设备 */

hw::BusRead Bt686Board::CpuSide::read(std::uint16_t address) { return board_.readCpu(address, true); }

hw::BusRead Bt686Board::CpuSide::peek(std::uint16_t address) { return board_.readCpu(address, false); }

void Bt686Board::CpuSide::write(std::uint16_t address, std::uint8_t value) { board_.writeCpu(address, value); }

}  /* namespace ember::bootstrap */
