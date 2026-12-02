/*
 * ------------------------------------------------------------------------
 * 名称：bung-board.cpp
 * 说明：邦谷主板的实现：CPU 与 PPU 两侧的存储译码、整机寄存器、周期计数 IRQ、
 *       背景图案的外部锁存、软盘游戏的装载与 mapper 芯片接线、鼠标报告。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：映射表（程序窗口、视频窗口）只在与固件用法对应的寄存器写入时才重新计算，
 *       不是每次访问都按寄存器现算；没有重算的寄存器写入不会改变映射，固件靠这个顺序工作。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/bung/bung-board.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <utility>

#include "contracts/hardware/hardware-error.hpp"
#include "logic/hardware/mapper-chips/mmc3/mmc3.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/hash/crc32.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

/** 程序窗口里一个 8K 页的大小与页内偏移掩码。 */
constexpr std::uint32_t PROGRAM_PAGE_SIZE = 0x2000;
constexpr std::uint16_t PROGRAM_PAGE_MASK = 0x1FFF;
/** 视频窗口里一个 1K 页的大小与页内偏移掩码。 */
constexpr std::uint32_t VIDEO_PAGE_SIZE = 0x400;
constexpr std::uint16_t VIDEO_PAGE_MASK = 0x3FF;
/** 软盘游戏的程序页数与字符页数上限（程序 RAM 与字符 RAM 的容量决定）。 */
constexpr unsigned GAME_PROGRAM_PAGES_LIMIT = static_cast<unsigned>(BungBoard::GAME_RAM_SIZE / PROGRAM_PAGE_SIZE);
constexpr unsigned CHARACTER_PAGES_LIMIT = static_cast<unsigned>(BungBoard::CHARACTER_RAM_SIZE / VIDEO_PAGE_SIZE);
constexpr unsigned SMALL_CHARACTER_PAGES_LIMIT = static_cast<unsigned>(BungBoard::SMALL_CHARACTER_RAM_SIZE / VIDEO_PAGE_SIZE);
/** 软盘游戏的交接地址范围。 */
constexpr std::uint16_t HANDOVER_FIRST = 0x42FC;
constexpr std::uint16_t HANDOVER_LAST = 0x42FF;
/** 鼠标报告放在系统程序 RAM 的哪里。 */
constexpr std::uint16_t MOUSE_REPORT_ADDRESS = 0xFFAB;
/** DOR 的位 2：为 0 时软驱控制器处于复位。 */
constexpr std::uint8_t DOR_NOT_RESET = 0x04;
/** 周期计数器向上数到这个值就发出 IRQ。 */
constexpr std::uint16_t COUNTER_TOP = 0xFFFF;
/** 字符 RAM 顶部放逐图块字符页表的 1K 页号：两张名称表各一份。 */
constexpr std::uint32_t AUTO_TABLE_PAGE = 0x1F8;
/** 扫雷类游戏的字符页表在字符 RAM 里的 1K 页号。 */
constexpr std::uint32_t MINE_TABLE_PAGE = 0x1FA;
/** 有一个软盘游戏需要横向镜像，按它的程序内容的校验值认出。 */
constexpr std::uint32_t HORIZONTAL_MIRROR_GAME_CRC = 0x0B6DB15DU;
/** 开机画面把 $1000 的字符页换成按名称表行选的页：$4194 的取值范围。 */
constexpr std::uint8_t LOGO_FIRST = 0x40;
constexpr std::uint8_t LOGO_LAST = 0x43;
/** 软盘游戏的装载程序在内部 RAM 里留下标记的位置与标记。 */
constexpr std::uint16_t DISK_GAME_MARK_ADDRESS = 0x0600;
constexpr std::size_t DISK_GAME_MARK_RANGE = 0x10;
constexpr char DISK_GAME_MARK[] = "FC GAMES";
/** 装载程序在内部 RAM 里记下的字符页数（8K 一页）的位置。 */
constexpr std::uint16_t DISK_GAME_CHARACTER_PAGES_ADDRESS = 0x0609;
/** 软盘镜像里按内容判断盘种类的区域。 */
constexpr std::size_t DISK_DETECT_START = 0x2600;
constexpr std::size_t DISK_DETECT_LENGTH = 0x1C00;

/** 在字节区间里找一段文字。 */
bool containsText(const std::vector<std::uint8_t>& image, std::size_t start, std::size_t length, const char* text) {
  if (start >= image.size()) return false;
  const std::size_t end = std::min(image.size(), start + length);
  const std::string needle(text);
  return std::search(image.begin() + static_cast<std::ptrdiff_t>(start), image.begin() + static_cast<std::ptrdiff_t>(end), needle.begin(), needle.end(),
                     [](std::uint8_t byte, char ch) { return byte == static_cast<std::uint8_t>(ch); }) != image.begin() + static_cast<std::ptrdiff_t>(end);
}

}  // namespace

// ---------------------------------------------------------------- 创建与复位

BungBoard::BungBoard(std::vector<std::uint8_t> rom, hw::Scheduler& scheduler, hw::IrqLine& irq, logic::hardware::Ppu2c02& ppu, logic::hardware::FdcUpd765& fdc, hw::FloppyDrive& drive,
                     logic::hardware::SpeechLpc& speech, logic::hardware::KeyboardBung& keyboard, logic::hardware::MouseBung& mouse, GameChips chips,
                     std::function<std::uint8_t(std::uint16_t)> readInternalRam, hw::MasterTime lineTicks, hw::MasterTime cpuCycleTicks)
    : scheduler_(scheduler),
      irq_(irq),
      counterSource_(irq.addSource()),
      keyboardSource_(irq.addSource()),
      ppu_(ppu),
      floppy_(fdc),
      drive_(drive),
      speech_(speech),
      keyboard_(keyboard),
      mouse_(mouse),
      chips_(chips),
      readInternalRam_(std::move(readInternalRam)),
      lineTicks_(lineTicks),
      cpuCycleTicks_(cpuCycleTicks),
      rom_(std::move(rom)),
      programRam_(PROGRAM_RAM_SIZE, 0),
      gameRam_(GAME_RAM_SIZE, 0),
      saveRam_(SAVE_RAM_SIZE, 0),
      characterRam_(CHARACTER_RAM_SIZE, 0),
      smallCharacterRam_(SMALL_CHARACTER_RAM_SIZE, 0),
      boardRam_(BOARD_RAM_SIZE, 0) {
  if (rom_.size() != ROM_SIZE) {
    throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "邦谷的 BIOS 必须是 " + std::to_string(ROM_SIZE) + " 字节，收到 " + std::to_string(rom_.size()) + " 字节");
  }
  if (lineTicks_ < 1 || cpuCycleTicks_ < 1) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "邦谷主板的行与 CPU 周期占的主时钟周期数必须大于 0");
  keyboard_.requestChanged = [this](bool) { updateIrq(); };
  reset(true);
}

void BungBoard::reset(bool power) {
  // 软复位不动主板：窗口与寄存器保持原样，处理器按现在的映射取复位向量。
  if (!power) return;
  std::fill(programRam_.begin(), programRam_.end(), std::uint8_t{0});
  std::fill(gameRam_.begin(), gameRam_.end(), std::uint8_t{0});
  std::fill(saveRam_.begin(), saveRam_.end(), std::uint8_t{0});
  std::fill(characterRam_.begin(), characterRam_.end(), std::uint8_t{0});
  std::fill(smallCharacterRam_.begin(), smallCharacterRam_.end(), std::uint8_t{0});
  std::fill(boardRam_.begin(), boardRam_.end(), std::uint8_t{0});
  nametable_.fill(0);
  tileBanks_.fill(0);

  regs_.fill(0);
  regs_[0x03] = 0xFF;
  loadMode_ = true;
  mirroring_ = 0;
  gameMode_ = 0;
  gameProgramPages_ = 4;
  gameCharacterPages_ = 0;

  diskGame_ = false;
  gameStarted_ = false;
  videoModeSet_ = false;
  linesPerFrame_ = pendingLinesPerFrame_ = LINES_PER_FRAME;
  haveDisk_ = false;
  diskType_ = detectDiskType();
  externalLatch_ = true;
  logoActive_ = false;
  autoBank_ = false;
  lastNametableAddress_ = 0x2000;
  cpuVideoRead_ = false;

  irqEnabled_ = false;
  counterIrqPending_ = false;
  counterBase_ = 0;
  counterRunning_ = false;
  counterDown_ = false;
  if (counterEvent_ != hw::NO_EVENT) scheduler_.cancel(counterEvent_);
  counterEvent_ = hw::NO_EVENT;

  chips_.mmc1.reset();
  chips_.mmc2.reset();
  chips_.mmc3.reset();

  // 上电时 $8000-$FFFF 是 BIOS 的 32K，图案区是字符 RAM 的第一个 8K，名称表垂直镜像。
  setRomBanks(0, 1, 2, 3);
  setCharacterBank8K(0);
  setVramMirror(1);
  updateIrq();
}

// ---------------------------------------------------------------- CPU 侧总线设备

hw::BusRead BungBoard::CpuSide::read(std::uint16_t address) {
  std::uint8_t mask = 0xFF;
  const std::uint8_t value = board_.readCpu(address, true, mask);
  return hw::driveBus(value, mask);
}

hw::BusRead BungBoard::CpuSide::peek(std::uint16_t address) {
  std::uint8_t mask = 0xFF;
  const std::uint8_t value = board_.readCpu(address, false, mask);
  return hw::driveBus(value, mask);
}

void BungBoard::CpuSide::write(std::uint16_t address, std::uint8_t value) {
  if (address < 0x4100U) return;
  if (address < 0x6000U) {
    board_.writeLow(address, value);
  } else if (address < 0x8000U) {
    board_.writeSaveWindow(address, value);
  } else {
    board_.writeHigh(address, value);
  }
}

std::uint8_t BungBoard::readCpu(std::uint16_t address, bool sideEffects, std::uint8_t& drivenMask) {
  drivenMask = 0xFF;
  if (address < 0x4100U) {
    drivenMask = 0;
    return 0;
  }
  if (address < 0x6000U) return readLow(address, sideEffects);
  if (address < 0x8000U) return readSaveWindow(address);
  return readHigh(address);
}

std::uint8_t BungBoard::readLow(std::uint16_t address, bool sideEffects) {
  if (address < 0x4400U) {
    switch (address) {
      case 0x4188:
        return floppy_.readRegister(4, sideEffects);
      case 0x4189:
        return floppy_.readRegister(5, sideEffects);
      case 0x418B:
        return floppy_.readRegister(2, sideEffects);
      case 0x418E:
        return sideEffects ? keyboard_.readStatus() : keyboard_.status();
      case 0x418F:
        // 状态里没有可读的位；读它只是清掉键盘的中断请求。
        if (sideEffects) keyboard_.clearRequest();
        return 0;
      case 0x41A1:
        return static_cast<std::uint8_t>(counterValue() & 0xFFU);
      case 0x41A2:
        return static_cast<std::uint8_t>(counterValue() >> 8);
      case 0x41AB:
        return haveDisk_ ? static_cast<std::uint8_t>(regs_[0x2B] | 0x10U) : regs_[0x2B];
      case 0x41AC:
        return speech_.peek(address).value;
      case 0x41AE:
        return regs_[0x2E];
      case 0x41AF:
        return haveDisk_ ? static_cast<std::uint8_t>(regs_[0x2F] | 0x01U) : regs_[0x2F];
      default:
        break;
    }
  }
  return boardRam_[address & 0x1FFFU];
}

void BungBoard::writeLow(std::uint16_t address, std::uint8_t value) {
  if (address >= 0x4400U) {
    boardRam_[address & 0x1FFFU] = value;
    return;
  }
  if (address >= 0x4180U && address <= 0x41BFU) regs_[address & 0x3FU] = value;
  switch (address) {
    case 0x4181:
      // 自带游戏位决定键盘的中断请求接不接到 CPU。
      updateIrq();
      boardRam_[address & 0x1FFFU] = value;
      break;
    case 0x4182:
      mirrorSync();
      rearmCounter();
      break;
    case 0x4188:
      floppy_.writeRegister(7, value);
      break;
    case 0x4189:
      releaseFloppyReset();
      floppy_.writeRegister(5, value);
      break;
    case 0x418B:
      floppy_.writeRegister(2, value);
      break;
    case 0x418E:
      keyboard_.writeControl(value);
      break;
    case 0x4194:
    case 0x4195:
      if (diskGame_ && !ownGame()) setGameNametableRam(2);
      break;
    case 0x4198:
    case 0x4199:
    case 0x419A:
    case 0x419B:
    case 0x419C:
    case 0x419D:
    case 0x419E:
    case 0x419F:
      writeCharacterRegister(address, value);
      break;
    case 0x41A0:
      break;
    case 0x41A1:
      materializeCounter();
      counterBase_ = static_cast<std::uint16_t>((counterBase_ & 0xFF00U) | value);
      rearmCounter();
      break;
    case 0x41A2:
      materializeCounter();
      counterBase_ = static_cast<std::uint16_t>((counterBase_ & 0x00FFU) | (static_cast<std::uint16_t>(value) << 8));
      rearmCounter();
      break;
    case 0x41A3:
      materializeCounter();
      irqEnabled_ = (value & 1U) != 0;
      counterIrqPending_ = false;
      rearmCounter();
      updateIrq();
      break;
    case 0x41A4:
      if (mmc2Mode()) {
        chips_.mmc2.writeRegister(0xF000, value);
        applyChipMirroring(chips_.mmc2);
        break;
      }
      if (diskGame_ && !ownGame()) {
        if ((value & 0x10U) != 0) {
          setGameNametableRam(value);
        } else {
          setVramMirror((value & 2U) != 0 ? ((value & 1U) != 0 ? 0U : 1U) : ((value & 1U) != 0 ? 4U : 3U));
        }
      }
      break;
    case 0x41A5:
    case 0x41B5:
      break;
    case 0x41AC:
      if ((value & 0xF0U) == 0x50U) {
        speech_.writeNibble(static_cast<std::uint8_t>(value & 0x0FU));
      } else {
        speech_.reset(false);
      }
      break;
    case 0x42FC:
    case 0x42FD:
    case 0x42FE:
    case 0x42FF:
      handOver(address, value);
      break;
    default:
      boardRam_[address & 0x1FFFU] = value;
      break;
  }
}

// ---------------------------------------------------------------- $6000-$FFFF

std::uint8_t BungBoard::readSaveWindow(std::uint16_t address) const {
  // 装载模式且没有选存档 RAM 时，$6000-$7FFF 是读组里 32K 的后 8K。
  if (loadMode_ && !saveRamEnabled()) return programRam_[(static_cast<std::size_t>(regs_[0x10] & 0x0FU) << 15) | (address & 0x7FFFU)];
  return saveRam_[(static_cast<std::size_t>(regs_[0x2F] & 3U) << 13) | (address & 0x1FFFU)];
}

void BungBoard::writeSaveWindow(std::uint16_t address, std::uint8_t value) {
  if (loadMode_ && !saveRamEnabled()) {
    programRam_[(static_cast<std::size_t>(regs_[0x11] & 0x0FU) << 15) | (address & 0x7FFFU)] = value;
    return;
  }
  saveRam_[(static_cast<std::size_t>(regs_[0x2F] & 3U) << 13) | (address & 0x1FFFU)] = value;
}

std::uint8_t BungBoard::peekProgram(std::uint16_t address) const { return readHigh(address); }

BungBoard::CpuLocation BungBoard::locate(std::uint16_t address) const {
  using Kind = CpuLocation::Kind;
  if (address < 0x4100U) return {};
  if (address < 0x6000U) {
    if (address >= 0x4180U && address <= 0x41BFU) return {Kind::Register, static_cast<std::size_t>(address - 0x4180U)};
    return {Kind::BoardRam, static_cast<std::size_t>(address & 0x1FFFU)};
  }
  if (address < 0x8000U) {
    if (loadMode_ && !saveRamEnabled()) return {Kind::ProgramRam, (static_cast<std::size_t>(regs_[0x10] & 0x0FU) << 15) | (address & 0x7FFFU)};
    return {Kind::SaveRam, (static_cast<std::size_t>(regs_[0x2F] & 3U) << 13) | (address & 0x1FFFU)};
  }
  if (loadMode_) {
    if (address >= 0xE000U) {
      const std::size_t page = address >= 0xF000U ? 7U : biosPage();
      const std::size_t offset = (static_cast<std::size_t>(biosGroup()) << 15) | (page << 12) | (address & 0x0FFFU);
      return offset < rom_.size() ? CpuLocation{Kind::Rom, offset} : CpuLocation{};
    }
    return {Kind::ProgramRam, (static_cast<std::size_t>(regs_[0x10] & 0x0FU) << 15) | (address & 0x7FFFU)};
  }
  if (systemMode()) return {Kind::ProgramRam, systemBankOffset(address) & (PROGRAM_RAM_SIZE - 1)};
  const ProgramBank& bank = programBanks_[(address - 0x8000U) >> 13];
  const std::size_t offset = static_cast<std::size_t>(bank.page) * PROGRAM_PAGE_SIZE + (address & PROGRAM_PAGE_MASK);
  if (bank.kind == ProgramBank::Kind::Rom) return {Kind::Rom, offset & (ROM_SIZE - 1)};
  return {Kind::GameRam, offset & (GAME_RAM_SIZE - 1)};
}

BungBoard::VideoLocation BungBoard::locateVideo(std::uint16_t address) const {
  const std::uint16_t folded = address >= 0x3000U ? static_cast<std::uint16_t>(address & 0x2FFFU) : address;
  const VideoBank& bank = videoBanks_[folded >> 10];
  const std::size_t offset = static_cast<std::size_t>(bank.page) * VIDEO_PAGE_SIZE + (folded & VIDEO_PAGE_MASK);
  switch (bank.kind) {
    case VideoBank::Kind::CharacterRam:
      return {VideoLocation::Kind::CharacterRam, offset & (CHARACTER_RAM_SIZE - 1)};
    case VideoBank::Kind::SmallCharacterRam:
      return {VideoLocation::Kind::SmallCharacterRam, offset & (SMALL_CHARACTER_RAM_SIZE - 1)};
    case VideoBank::Kind::Nametable:
      break;
  }
  return {VideoLocation::Kind::Nametable, offset & (NAMETABLE_SIZE - 1)};
}

std::uint8_t BungBoard::readHigh(std::uint16_t address) const {
  if (loadMode_) {
    if (address >= 0xE000U) {
      // $F000-$FFFF 固定是所选 BIOS 组的最后一个 4K 页，
      // $E000-$EFFF 按 $4180 选；这个机型只有第 0 组有内容。
      const std::size_t page = address >= 0xF000U ? 7U : biosPage();
      const std::size_t offset = (static_cast<std::size_t>(biosGroup()) << 15) | (page << 12) | (address & 0x0FFFU);
      return offset < rom_.size() ? rom_[offset] : std::uint8_t{0};
    }
    return programRam_[(static_cast<std::size_t>(regs_[0x10] & 0x0FU) << 15) | (address & 0x7FFFU)];
  }
  if (systemMode()) return readSystemBank(address);
  const ProgramBank& bank = programBanks_[(address - 0x8000U) >> 13];
  const std::size_t offset = static_cast<std::size_t>(bank.page) * PROGRAM_PAGE_SIZE + (address & PROGRAM_PAGE_MASK);
  if (bank.kind == ProgramBank::Kind::Rom) return rom_[offset & (ROM_SIZE - 1)];
  return gameRam_[offset & (GAME_RAM_SIZE - 1)];
}

void BungBoard::writeHigh(std::uint16_t address, std::uint8_t value) {
  if (loadMode_) {
    if (address <= 0xDFFFU) programRam_[(static_cast<std::size_t>(regs_[0x11] & 0x0FU) << 15) | (address & 0x7FFFU)] = value;
    return;
  }
  switch (machineMode()) {
    case MACHINE_OLD:
      setGameProgram(value);
      break;
    case MACHINE_NEW:
      writeSystemBank(address, value);
      break;
    case MACHINE_MMC1:
      chips_.mmc1.writeRegister(address, value);
      applyMmc1();
      break;
    default:
      chips_.mmc3.writeRegister(address, value);
      applyMmc3();
      // 镜像只由 $A000 的偶地址写入决定。
      if ((address & 0xE001U) == 0xA000U) applyChipMirroring(chips_.mmc3);
      break;
  }
}

std::size_t BungBoard::systemBankOffset(std::uint16_t address) const {
  switch (programSize()) {
    case 0:
      // 8K 页：四个窗口各有一个页寄存器（$4190-$4193）。
      return (static_cast<std::size_t>(regs_[0x10U | ((address >> 13) & 3U)] & ((programMask() << 2) | 3U)) << 13) | (address & 0x1FFFU);
    case 1:
      // 16K 页：$8000 与 $C000 各有一个页寄存器（$4190、$4192）。
      return (static_cast<std::size_t>(regs_[0x10U | ((address >> 13) & 2U)] & ((programMask() << 1) | 1U)) << 14) | (address & 0x3FFFU);
    default:
      return (static_cast<std::size_t>(regs_[0x10] & programMask()) << 15) | (address & 0x7FFFU);
  }
}

std::uint8_t BungBoard::readSystemBank(std::uint16_t address) const { return programRam_[systemBankOffset(address) & (PROGRAM_RAM_SIZE - 1)]; }

void BungBoard::writeSystemBank(std::uint16_t address, std::uint8_t value) { programRam_[systemBankOffset(address) & (PROGRAM_RAM_SIZE - 1)] = value; }

// ---------------------------------------------------------------- 字符页寄存器

void BungBoard::writeCharacterRegister(std::uint16_t address, std::uint8_t value) {
  if (loadMode_) {
    setCharacterBank8K(regs_[0x18] & 0x3FU);
    return;
  }
  const unsigned mask = characterMask();
  if (mmc2Mode()) {
    chips_.mmc2.writeRegister(static_cast<std::uint16_t>(((address & 3U) << 12) + 0xB000U), static_cast<std::uint8_t>(value & ((mask << 3) | 7U)));
    applyMmc2();
    return;
  }
  const unsigned slot = address & 7U;
  switch (characterSize()) {
    case 0:
      setCharacterBank1K(slot, regs_[0x18U | slot] & ((mask << 5) | 31U));
      break;
    case 1:
      setCharacterBank2K(slot & ~1U, regs_[0x18U | (slot & ~1U)] & ((mask << 4) | 15U));
      break;
    case 2:
      setCharacterBank4K(slot & ~3U, regs_[0x18U | (slot & ~3U)] & ((mask << 3) | 7U));
      break;
    default:
      setCharacterBank8K(regs_[0x18] & ((mask << 2) | 3U));
      break;
  }
}

// ---------------------------------------------------------------- 软盘游戏

namespace {

/** 软盘游戏的运行模式：交接值位 7-5 为 0 时按程序页数定（32 页是 1，否则 2）。 */
unsigned gameModeFor(std::uint8_t value, unsigned programPages) {
  const unsigned field = (value >> 5) & 7U;
  if (field != 0) return field;
  return programPages == 0x20 ? 1U : 2U;
}

}  // namespace

void BungBoard::handOver(std::uint16_t address, std::uint8_t value) {
  mirroring_ = ((address & 1U) != 0 ? 2U : 0U) | ((value & 0x10U) != 0 ? 1U : 0U);
  if (diskGame_ && !ownGame()) {
    mirroring_ = (address & 1U) != 0 ? ((value & 0x10U) != 0 ? 0U : 1U) : ((value & 0x10U) != 0 ? 4U : 3U);
    setVramMirror(mirroring_);
    gameMode_ = static_cast<std::uint8_t>(gameModeFor(value, gameProgramPages_));
  }
  if (systemMode()) mirrorSync();
  loadMode_ = false;

  // 软盘游戏的装载程序在内部 RAM 的 $0600 起留了标记。
  if (!diskGame_) {
    std::string range;
    for (std::size_t index = 0; index < DISK_GAME_MARK_RANGE; ++index) range.push_back(static_cast<char>(readInternalRam_(static_cast<std::uint16_t>(DISK_GAME_MARK_ADDRESS + index))));
    if (range.find(DISK_GAME_MARK) != std::string::npos) diskGame_ = true;
  }
  if (diskGame_ && !gameStarted_) {
    startDiskGame(value);
    gameStarted_ = true;
  }
  updateIrq();
}

void BungBoard::startDiskGame(std::uint8_t value) {
  const unsigned pages = std::min(static_cast<unsigned>(programMask() + 1U) << 2, GAME_PROGRAM_PAGES_LIMIT);
  gameProgramPages_ = pages;
  gameCharacterPages_ = readInternalRam_(DISK_GAME_CHARACTER_PAGES_ADDRESS);
  std::copy(programRam_.begin(), programRam_.end(), gameRam_.begin());
  setGameBanks(0, 1, pages - 2, pages - 1);

  gameMode_ = static_cast<std::uint8_t>(gameModeFor(value, pages));
  const unsigned top = pages >> ((pages == 0x20 && gameCharacterPages_ == 0) ? 1U : 0U);
  if (gameMode_ == 1) setGameBanks(top - 4, top - 3, top - 2, top - 1);
  if (gameMode_ == 3) setGameBanks(pages - 2, pages - 1, pages - 4, pages - 3);
  if (gameMode_ == 4 && gameCharacterPages_ == 0) setGameBanks(0, 1, 0x0E, 0x0F);
  resetGameChips();

  if (oldGameMode()) setVramMirror((value & 0x10U) == 0 ? 1U : 0U);
  if ((mmc1Mode() || mmc3Mode()) && mirrorType() < 4) mirrorSync();
  if (systemMode()) setVramMirror(3);
  if (ownGame()) {
    diskType_ = 1;
    setVramMirror(1);
  } else {
    externalLatch_ = false;
    const std::span<const std::uint8_t> program(gameRam_.data(), std::size_t{pages} * PROGRAM_PAGE_SIZE);
    if (shared::crc32(program) == HORIZONTAL_MIRROR_GAME_CRC) setVramMirror(0);
  }
}

void BungBoard::resetGameChips() {
  const unsigned pages = gameProgramPages_;
  if (mmc1Mode()) {
    chips_.mmc1.reset();
    chips_.mmc1.setLastProgramBank(pages / 2 - 1);
    setGameBanks(0, 1, pages - 2, pages - 1);
    setCharacterBank8K(0);
  }
  if (mmc2Mode()) {
    chips_.mmc2.reset();
    chips_.mmc2.writeRegister(0xC000, 4);
    setGameBanks(0, pages - 3, pages - 2, pages - 1);
    setCharacterBank4K(0, 4);
    setCharacterBank4K(4, 0);
  }
  if (mmc3Mode()) {
    chips_.mmc3.reset();
    applyMmc3();
  }
}

// ---------------------------------------------------------------- 程序窗口

void BungBoard::setRomBanks(unsigned first, unsigned second, unsigned third, unsigned fourth) {
  const unsigned pages[4] = {first, second, third, fourth};
  for (unsigned slot = 0; slot < 4; ++slot) programBanks_[slot] = ProgramBank{ProgramBank::Kind::Rom, pages[slot] & 3U};
}

void BungBoard::setGameBank8K(unsigned slot, unsigned bank) { programBanks_[slot & 3U] = ProgramBank{ProgramBank::Kind::GameRam, bank % GAME_PROGRAM_PAGES_LIMIT}; }

void BungBoard::setGameBank16K(unsigned slot, unsigned bank) {
  setGameBank8K(slot, bank * 2);
  setGameBank8K(slot + 1, bank * 2 + 1);
}

void BungBoard::setGameBank32K(unsigned bank) {
  for (unsigned index = 0; index < 4; ++index) setGameBank8K(index, bank * 4 + index);
}

void BungBoard::setGameBanks(unsigned first, unsigned second, unsigned third, unsigned fourth) {
  setGameBank8K(0, first);
  setGameBank8K(1, second);
  setGameBank8K(2, third);
  setGameBank8K(3, fourth);
}

void BungBoard::setGameProgram(std::uint8_t value) {
  switch (gameMode_) {
    case 1:
      setGameBank16K(0, (value >> 2) & 0x0FU);
      setCharacterBank8K(value & 3U);
      break;
    case 2:
      setGameBank16K(0, value);
      break;
    case 3:
      setGameBank16K(2, value);
      break;
    case 4:
      setGameBank32K((value >> 4) & 7U);
      setCharacterBank8K((value & 3U) | ((value & 0x40U) >> 4));
      break;
    case 5:
    case 6:
      setCharacterBank8K(value);
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------- 视频窗口

void BungBoard::setCharacterBank1K(unsigned slot, unsigned bank) { videoBanks_[slot & 7U] = VideoBank{VideoBank::Kind::CharacterRam, bank % CHARACTER_PAGES_LIMIT}; }

void BungBoard::setCharacterBank2K(unsigned slot, unsigned bank) {
  setCharacterBank1K(slot, bank * 2);
  setCharacterBank1K(slot + 1, bank * 2 + 1);
}

void BungBoard::setCharacterBank4K(unsigned slot, unsigned bank) {
  for (unsigned index = 0; index < 4; ++index) setCharacterBank1K(slot + index, bank * 4 + index);
}

void BungBoard::setCharacterBank8K(unsigned bank) {
  for (unsigned index = 0; index < 8; ++index) setCharacterBank1K(index, bank * 8 + index);
}

void BungBoard::setSmallCharacterBank1K(unsigned slot, unsigned bank) { videoBanks_[slot & 7U] = VideoBank{VideoBank::Kind::SmallCharacterRam, bank % SMALL_CHARACTER_PAGES_LIMIT}; }

void BungBoard::setVramMirror(unsigned type) {
  static constexpr std::uint8_t PAGES[5][4] = {{0, 0, 1, 1}, {0, 1, 0, 1}, {0, 1, 2, 3}, {0, 0, 0, 0}, {1, 1, 1, 1}};
  const unsigned index = type < 5 ? type : 1U;
  for (unsigned slot = 0; slot < 4; ++slot) videoBanks_[8 + slot] = VideoBank{VideoBank::Kind::Nametable, PAGES[index][slot]};
}

void BungBoard::mirrorSync() {
  switch (mirrorType()) {
    case 0:
      setVramMirror(3);
      break;
    case 1:
      setVramMirror(4);
      break;
    case 2:
      setVramMirror(1);
      break;
    case 3:
      setVramMirror(0);
      break;
    case 4:
      setVramMirror((mirroring_ & 1U) != 0 ? 4U : 3U);
      break;
    case 5:
      setVramMirror((mirroring_ & 1U) != 0 ? 0U : 1U);
      break;
    default:
      switch (mirroring_ & 3U) {
        case 0:
          setVramMirror(3);
          break;
        case 1:
          setVramMirror(4);
          break;
        case 2:
          setVramMirror(1);
          break;
        default:
          setVramMirror(0);
          break;
      }
      break;
  }
}

void BungBoard::setGameNametableRam(std::uint8_t data) {
  // 名称表接到字符 RAM 的页：四个窗口按 data 的位 1-0 选 $4194 或 $4195 的页号，位 4 再加 128。
  const unsigned offset = (data & 0x10U) != 0 ? 0x80U : 0U;
  const unsigned select = data & 3U;
  const unsigned first = regs_[select == 1 ? 0x15 : 0x14];
  const unsigned second = regs_[(select % 3U) != 0 ? 0x15 : 0x14];
  const unsigned third = regs_[(select & 1U) != 0 ? 0x15 : 0x14];
  const unsigned fourth = regs_[select != 0 ? 0x15 : 0x14];
  const unsigned banks[4] = {first, second, third, fourth};
  for (unsigned slot = 0; slot < 4; ++slot) videoBanks_[8 + slot] = VideoBank{VideoBank::Kind::CharacterRam, (banks[slot] + offset) % CHARACTER_PAGES_LIMIT};
}

// ---------------------------------------------------------------- 软盘游戏的 mapper 芯片

void BungBoard::applyChipMirroring(hw::MapperCircuit& chip) {
  const auto mirroring = chip.mirroring();
  if (!mirroring) return;
  switch (*mirroring) {
    case hw::CircuitMirroring::Vertical:
      setVramMirror(1);
      break;
    case hw::CircuitMirroring::Horizontal:
      setVramMirror(0);
      break;
    case hw::CircuitMirroring::Single0:
      setVramMirror(3);
      break;
    case hw::CircuitMirroring::Single1:
      setVramMirror(4);
      break;
  }
}

unsigned BungBoard::gameFixedBank(unsigned chipPage) const {
  if (chipPage == logic::hardware::mapper_chips::Mmc3::SECOND_LAST_PROGRAM_BANK) return gameProgramPages_ - 2;
  if (chipPage == logic::hardware::mapper_chips::Mmc3::LAST_PROGRAM_BANK) return gameProgramPages_ - 1;
  return chipPage;
}

void BungBoard::applyMmc1() {
  const logic::hardware::mapper_chips::Mmc1& chip = chips_.mmc1;
  if (chip.bankSize(hw::BankSpace::Program, 0x8000) == 0x8000) {
    setGameBank32K(chip.bank(hw::BankSpace::Program, 0x8000));
  } else {
    setGameBank16K(0, chip.bank(hw::BankSpace::Program, 0x8000));
    setGameBank16K(2, chip.bank(hw::BankSpace::Program, 0xC000));
  }
  if (gameCharacterPages_ != 0) {
    for (unsigned slot = 0; slot < 8; ++slot) setCharacterBank1K(slot, chip.bank(hw::BankSpace::Character, static_cast<std::uint16_t>(slot * VIDEO_PAGE_SIZE)));
  } else if (chip.characterFourK()) {
    for (unsigned slot = 0; slot < 8; ++slot) setSmallCharacterBank1K(slot, chip.bank(hw::BankSpace::Character, static_cast<std::uint16_t>(slot * VIDEO_PAGE_SIZE)));
  }
  if (chips_.mmc1.takeControlWrite()) applyChipMirroring(chips_.mmc1);
}

void BungBoard::applyMmc3() {
  const hw::MapperCircuit& chip = chips_.mmc3;
  for (unsigned slot = 0; slot < 4; ++slot) setGameBank8K(slot, gameFixedBank(chip.bank(hw::BankSpace::Program, static_cast<std::uint16_t>(0x8000U + slot * PROGRAM_PAGE_SIZE))));
  for (unsigned slot = 0; slot < 8; ++slot) {
    const unsigned bank = chip.bank(hw::BankSpace::Character, static_cast<std::uint16_t>(slot * VIDEO_PAGE_SIZE));
    if (gameCharacterPages_ != 0) {
      setCharacterBank1K(slot, bank);
    } else {
      setSmallCharacterBank1K(slot, bank);
    }
  }
}

void BungBoard::applyMmc2() {
  setCharacterBank4K(0, chips_.mmc2.bank(hw::BankSpace::Character, 0x0000));
  setCharacterBank4K(4, chips_.mmc2.bank(hw::BankSpace::Character, 0x1000));
}

// ---------------------------------------------------------------- PPU 侧总线设备

hw::BusRead BungBoard::PpuPort::read(std::uint16_t address) {
  // 先把 PPU 追赶到现在：这一步里画面的取指不能算成 CPU 的读。
  board_.ppu_.catchUp(board_.scheduler_.now());
  board_.cpuVideoRead_ = (address & 7U) == 7U;
  const hw::BusRead result = board_.ppu_.read(address);
  board_.cpuVideoRead_ = false;
  return result;
}

hw::BusRead BungBoard::PpuPort::peek(std::uint16_t address) { return board_.ppu_.peek(address); }

void BungBoard::PpuPort::write(std::uint16_t address, std::uint8_t value) { board_.ppu_.write(address, value); }

hw::BusRead BungBoard::VideoSide::read(std::uint16_t address) { return hw::driveBus(board_.readVideo(address, board_.cpuVideoRead_)); }

hw::BusRead BungBoard::VideoSide::peek(std::uint16_t address) { return hw::driveBus(board_.readMapped(address & 0x3FFFU)); }

void BungBoard::VideoSide::write(std::uint16_t address, std::uint8_t value) { board_.writeVideo(address, value); }

// ---------------------------------------------------------------- 视频存储

std::uint8_t BungBoard::readMapped(std::uint16_t address) const {
  const std::uint16_t folded = address >= 0x3000U ? static_cast<std::uint16_t>(address & 0x2FFFU) : address;
  const VideoBank& bank = videoBanks_[folded >> 10];
  const std::size_t offset = static_cast<std::size_t>(bank.page) * VIDEO_PAGE_SIZE + (folded & VIDEO_PAGE_MASK);
  switch (bank.kind) {
    case VideoBank::Kind::CharacterRam:
      return characterRam_[offset & (CHARACTER_RAM_SIZE - 1)];
    case VideoBank::Kind::SmallCharacterRam:
      return smallCharacterRam_[offset & (SMALL_CHARACTER_RAM_SIZE - 1)];
    case VideoBank::Kind::Nametable:
      return nametable_[offset & (NAMETABLE_SIZE - 1)];
  }
  return 0;
}

void BungBoard::writeMapped(std::uint16_t address, std::uint8_t value) {
  const std::uint16_t folded = address >= 0x3000U ? static_cast<std::uint16_t>(address & 0x2FFFU) : address;
  const VideoBank& bank = videoBanks_[folded >> 10];
  const std::size_t offset = static_cast<std::size_t>(bank.page) * VIDEO_PAGE_SIZE + (folded & VIDEO_PAGE_MASK);
  switch (bank.kind) {
    case VideoBank::Kind::CharacterRam:
      characterRam_[offset & (CHARACTER_RAM_SIZE - 1)] = value;
      break;
    case VideoBank::Kind::SmallCharacterRam:
      smallCharacterRam_[offset & (SMALL_CHARACTER_RAM_SIZE - 1)] = value;
      break;
    case VideoBank::Kind::Nametable:
      nametable_[offset & (NAMETABLE_SIZE - 1)] = value;
      break;
  }
}

bool BungBoard::backgroundFetch() const {
  const int dot = ppu_.dot();
  return dot <= 256 || dot >= 321;
}

std::uint8_t BungBoard::readVideo(std::uint16_t address, bool cpuRead) {
  const std::uint16_t masked = address & 0x3FFFU;
  // MMC3 看显存地址线 A12，CPU 的访问也算。
  if (mmc3Mode()) chips_.mmc3.onVideoAddress(masked);
  if (cpuRead) return readMapped(masked);

  if (masked >= 0x2000U) {
    // 取名称表字节：记下它的地址，后面的图案取指按它找外部锁存的字符页；
    // 开机画面此时按名称表所在行换 $1000 的字符页。
    if ((masked & VIDEO_PAGE_MASK) < 0x3C0U && backgroundFetch()) {
      lastNametableAddress_ = static_cast<std::uint16_t>(masked & 0x2FFFU);
      latchLogoBank(masked);
    }
    return readMapped(masked);
  }

  if (mmc2Mode()) {
    chips_.mmc2.onVideoAddress(masked);
    if (chips_.mmc2.takeBankChange()) applyMmc2();
  }
  if (externalLatch_ && backgroundFetch()) return readTile(masked);
  return readMapped(masked);
}

void BungBoard::writeVideo(std::uint16_t address, std::uint8_t value) {
  const std::uint16_t masked = address & 0x3FFFU;
  if (mmc3Mode()) chips_.mmc3.onVideoAddress(masked);
  writeMapped(masked, value);

  // $4194 为 $7E 且 $4198 为 $3F 时往字符 RAM 的 $1800-$1FFF 写数据，
  // 是图形屏幕在装入它自己的字符页表。
  if (regs_[0x14] == 0x7E) {
    if (regs_[0x18] == 0x3F && masked >= 0x1800U && masked < 0x2000U) autoBank_ = true;
  } else {
    autoBank_ = false;
  }
  // 每次写名称表都把当时的字符页（$4194）记进每图块字符页表。
  if (masked >= 0x2000U && (regs_[0x0D] & 0x02U) != 0) tileBanks_[((masked >> 10) << 10 & 0x400U) | (masked & VIDEO_PAGE_MASK)] = regs_[0x14];
}

std::uint8_t BungBoard::readTileFromCharacterRam(unsigned bank4K, std::uint16_t address) const {
  const std::size_t index = ((static_cast<std::size_t>(bank4K & ((characterMask() << 3) | 7U)) * 4U + ((address >> 10) & 3U)) << 10) + (address & VIDEO_PAGE_MASK);
  return characterRam_[index & (CHARACTER_RAM_SIZE - 1)];
}

std::uint8_t BungBoard::readTile(std::uint16_t address) {
  const unsigned mode = regs_[0x0D] & 3U;
  if (mode < 2) return readMapped(address);

  const std::uint16_t ntAddress = lastNametableAddress_;
  const unsigned ntIndex = (ntAddress >> 10) & 1U;
  const std::size_t ntOffset = ntAddress & VIDEO_PAGE_MASK;
  const std::uint8_t autoBank = characterRam_[((AUTO_TABLE_PAGE + (ntIndex | 4U | ((regs_[0x18] << 1) & 2U))) * VIDEO_PAGE_SIZE + ntOffset) & (CHARACTER_RAM_SIZE - 1)];
  const std::uint8_t tileBank = tileBanks_[(ntIndex << 10) | ntOffset];
  // 背景与精灵用同一张图案表时，这个图块没有单独的字符页。
  const bool sameTable = ((address >> 12) & 1U) == ((ppu_.control() >> 3) & 1U);

  if (mode == 2) {
    if (sameTable) {
      std::uint8_t value = readMapped(address);
      if (diskType_ == 1) {
        value = readTileFromCharacterRam(autoBank_ ? autoBank : tileBank, address);
        // 扫雷：字符页取自字符 RAM 里的另一张表。
        if (regs_[0x14] == 0x60 && regs_[0x18] == 0x30) {
          const std::uint8_t mineBank = characterRam_[((MINE_TABLE_PAGE + (ntIndex | 4U)) * VIDEO_PAGE_SIZE + ntOffset) & (CHARACTER_RAM_SIZE - 1)];
          value = readTileFromCharacterRam(mineBank, address);
        }
      }
      return value;
    }
    std::uint8_t value = readTileFromCharacterRam(static_cast<std::uint8_t>((regs_[0x18] << 1) | autoBank), address);
    // 启动标题画面：名称表里有特定的字样时，那两行按图块自己的字符页取。
    const bool title = readMapped(0x2367) == 0x53 && readMapped(0x2377) == 0x20 && readMapped(0x2387) == 0x6E && readMapped(0x2397) == 0x31 &&
                       ((ntOffset > 0x360 && ntOffset < 0x37F) || (ntOffset > 0x380 && ntOffset < 0x39F));
    if (title || diskType_ == 1 || logoActive_) value = readTileFromCharacterRam(tileBank, address);
    return value;
  }

  // 模式 3：1 位字形。
  if (sameTable) return readMapped(address);
  const unsigned tile = (address >> 5) & 0x7FU;
  const unsigned line = (address & 7U) | ((address >> 1) & 8U);
  const std::size_t index = ((static_cast<std::size_t>(tileBank & ((characterMask() << 4) | 15U)) * 2U + (tile >> 6)) << 10) + (((tile << 4) & VIDEO_PAGE_MASK) | line);
  const std::uint8_t data = characterRam_[index & (CHARACTER_RAM_SIZE - 1)];
  // 同一个字节喂两个位平面，各按一个 2 位的配方：0 全空，1 全满，2 原样，3 取反。
  const unsigned recipe = (address & 8U) != 0 ? (autoBank >> 2) & 3U : autoBank & 3U;
  switch (recipe) {
    case 0:
      return 0x00;
    case 1:
      return 0xFF;
    case 2:
      return data;
    default:
      return static_cast<std::uint8_t>(data ^ 0xFFU);
  }
}

// ---------------------------------------------------------------- IRQ

void BungBoard::updateIrq() {
  irq_.set(counterSource_, counterIrqPending_);
  irq_.set(keyboardSource_, keyboard_.requesting() && keyboardConnected());
}

std::uint16_t BungBoard::counterAt(hw::MasterTime now) const {
  if (!counterRunning_) return counterBase_;
  const hw::MasterTime elapsed = (now - counterRef_) / cpuCycleTicks_;
  if (counterDown_) return elapsed >= counterBase_ ? std::uint16_t{0} : static_cast<std::uint16_t>(counterBase_ - elapsed);
  return static_cast<std::uint16_t>((static_cast<std::int64_t>(counterBase_) + elapsed) & 0xFFFF);
}

std::uint16_t BungBoard::counterValue() const { return counterAt(scheduler_.now()); }

void BungBoard::materializeCounter() {
  const hw::MasterTime now = scheduler_.now();
  counterBase_ = counterAt(now);
  counterRef_ = now;
}

void BungBoard::rearmCounter() {
  materializeCounter();
  if (counterEvent_ != hw::NO_EVENT) scheduler_.cancel(counterEvent_);
  counterEvent_ = hw::NO_EVENT;
  counterRunning_ = false;
  // 只有模式 2 向上数、模式 3 向下数；其余模式计数器不走。
  const bool up = counterMode() == 2;
  const bool down = counterMode() == 3;
  if (!irqEnabled_ || (!up && !down)) return;
  counterRunning_ = true;
  counterDown_ = down;
  std::int64_t cycles = 0;
  if (down) {
    cycles = counterBase_ == 0 ? 1 : counterBase_;
  } else {
    cycles = counterBase_ < COUNTER_TOP ? COUNTER_TOP - counterBase_ : 1;
  }
  counterEvent_ = scheduler_.scheduleAt(counterRef_ + cycles * cpuCycleTicks_, *this, TAG_COUNTER);
}

void BungBoard::startFrameClock() {
  stopFrameClock();
  nextFrameTime_ = scheduler_.now() + static_cast<hw::MasterTime>(VISIBLE_LINES) * lineTicks_;
  frameEvent_ = scheduler_.scheduleAt(nextFrameTime_, *this, TAG_FRAME);
  // 周期计数器与 CPU 一起复位后重新开始。
  rearmCounter();
}

void BungBoard::stopFrameClock() {
  if (frameEvent_ != hw::NO_EVENT) scheduler_.cancel(frameEvent_);
  frameEvent_ = hw::NO_EVENT;
  if (counterEvent_ != hw::NO_EVENT) scheduler_.cancel(counterEvent_);
  counterEvent_ = hw::NO_EVENT;
  counterRunning_ = false;
}

void BungBoard::onEvent(hw::MasterTime /*when*/, std::uint32_t tag) {
  if (tag == TAG_COUNTER) {
    counterEvent_ = hw::NO_EVENT;
    // 数到头：发一次 IRQ 并关掉允许位，计数器停在尽头。
    counterBase_ = counterDown_ ? std::uint16_t{0} : COUNTER_TOP;
    counterRunning_ = false;
    irqEnabled_ = false;
    counterIrqPending_ = true;
    updateIrq();
    return;
  }
  linesPerFrame_ = pendingLinesPerFrame_;
  nextFrameTime_ += static_cast<hw::MasterTime>(linesPerFrame_) * lineTicks_;
  frameEvent_ = scheduler_.scheduleAt(nextFrameTime_, *this, TAG_FRAME);
  frameSync();
}

// ---------------------------------------------------------------- 每帧处理

void BungBoard::frameSync() {
  keyboard_.pollFrame(diskType_ != 1);
  if (drive_.inserted() && !haveDisk_) {
    diskType_ = detectDiskType();
    haveDisk_ = true;
  }
  // 自带游戏以外的软盘游戏开始运行后按 NTSC 制式显示。
  if (diskGame_ && gameStarted_ && !videoModeSet_) {
    videoModeSet_ = true;
    if (!ownGame()) {
      pendingLinesPerFrame_ = NTSC_LINES_PER_FRAME;
      if (videoModeChanged_) videoModeChanged_(true);
    }
  }
  depositMouseReport();
}

std::uint8_t BungBoard::detectDiskType() const {
  if (!drive_.inserted()) return 0;
  const std::vector<std::uint8_t>& image = drive_.image();
  if (containsText(image, DISK_DETECT_START, DISK_DETECT_LENGTH, "FCEC_CE")) return 1;
  if (containsText(image, DISK_DETECT_START, DISK_DETECT_LENGTH, "SMDOS") && containsText(image, DISK_DETECT_START, DISK_DETECT_LENGTH, "MCCDOS")) return 2;
  if (containsText(image, DISK_DETECT_START, DISK_DETECT_LENGTH, "JR_WINFD") && containsText(image, DISK_DETECT_START, DISK_DETECT_LENGTH, "BUNGWINS")) return 3;
  return 0;
}

void BungBoard::latchLogoBank(std::uint16_t address) {
  const std::uint8_t logoBank = regs_[0x14];
  if (logoBank < LOGO_FIRST || logoBank > LOGO_LAST || diskGame_) return;
  setCharacterBank4K(4, logoBank + ((address >> 8) & 3U) - 2U);
  logoActive_ = true;
}

void BungBoard::releaseFloppyReset() {
  const std::uint8_t dor = floppy_.readRegister(2, false);
  if ((dor & DOR_NOT_RESET) == 0) floppy_.writeRegister(2, static_cast<std::uint8_t>(dor | DOR_NOT_RESET));
}

void BungBoard::depositMouseReport() {
  const logic::hardware::MouseBung::Report report = mouse_.take();
  // 只在系统模式里放：别的模式里 $FFAB-$FFAD 是游戏自己的内容。
  if (loadMode_ || !systemMode()) return;
  const auto dx = static_cast<std::uint8_t>(report.dx);
  const auto dy = static_cast<std::uint8_t>(report.dy);
  // 第 0 个字节放按键与两个位移的最高两位，后两个字节放位移的低 6 位。
  const auto first = static_cast<std::uint8_t>(0xC0U | ((report.buttons & 1U) << 5) | ((report.buttons & 2U) << 3) | ((dy & 0xC0U) >> 4) | ((dx & 0xC0U) >> 6));
  writeSystemBank(MOUSE_REPORT_ADDRESS, first);
  writeSystemBank(MOUSE_REPORT_ADDRESS + 1, static_cast<std::uint8_t>(0x80U | (dx & 0x3FU)));
  writeSystemBank(MOUSE_REPORT_ADDRESS + 2, static_cast<std::uint8_t>(0x80U | (dy & 0x3FU)));
}

}  // namespace ember::bootstrap
