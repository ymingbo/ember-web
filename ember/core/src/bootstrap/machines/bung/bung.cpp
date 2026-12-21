/*
 * ------------------------------------------------------------------------
 * 名称：bung.cpp
 * 说明：主机型号 bung（邦谷学习机）的装配、电源、运行、输入与调试接口。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：CPU 总线：$0000-$1FFF 内部 RAM（2K 镜像）、
 *       $2000-$3FFF PPU（经主板代理）、$4000-$4013 与 $4015 APU、
 *       $4014 精灵 DMA、$4016-$4017 手柄 1（写 $4017 转给 APU 的帧计数器）、
 *       $4100-$FFFF 主板（存储与整机寄存器，见 bung-board.hpp）；$4018-$40FF 无设备（开放总线）；
 *       PPU 总线：$0000-$3EFF 由主板译码（字符 RAM 与名称表显存），调色板在 PPU 内。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/bung/bung.hpp"

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <variant>

#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "bootstrap/hardware/peripheral-timing.hpp"
#include "bootstrap/hardware/media-identity.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

using debugging::checkRange;
using debugging::field;
using debugging::unknownSpace;

constexpr std::size_t INTERNAL_RAM_SIZE = 2048;
constexpr std::size_t CPU_SPACE_SIZE = 0x10000;
constexpr std::size_t PPU_SPACE_SIZE = 0x4000;
constexpr std::size_t OAM_SIZE = 256;
constexpr std::size_t PALETTE_SIZE = 32;

/** 调色板的存储下标：$3F10、$3F14、$3F18、$3F1C 镜像 $3F00、$3F04、$3F08、$3F0C。 */
std::size_t paletteSlot(std::uint32_t address) {
  std::size_t index = address & 0x1FU;
  if ((index & 0x13U) == 0x10U) index &= ~std::size_t{0x10U};
  return index;
}

}  /* namespace */

/* ---------------------------------------------------------------- 装配 */

BungMachine::BungMachine(std::vector<std::uint8_t> bios, hw::FloppyActivity* floppyActivity, std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive, hw::PrinterOutput* printerOutput)
    : cartridgeIrq_(irq_),
      ram_(INTERNAL_RAM_SIZE),
      ramDevice_(ram_),
      apu_(cpuBus_, scheduler_, irq_, rdy_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}, MASTER_CLOCK_HZ / static_cast<double>(CPU_TICKS_PER_CYCLE), false),
      ppu_(scheduler_, ppuBus_, nmi_, hw::ClockDomain{PPU_TICKS_PER_DOT}, 0,
           [this, &bios] {
             const bool kw = BungBoard::identify(bios) != BungBoard::Bios::Standard;
             logic::hardware::Ppu2c02::Options options{kw ? BungBoard::KW_LINES_PER_FRAME : SCANLINES_PER_FRAME, false, kw ? BungBoard::KW_VBLANK_LINE : VBLANK_LINE};
             options.addressLoaded = [this](std::uint16_t address) { board_.onVideoAddressLoaded(address); };
             return options;
           }()),
      dma_(cpuBus_, scheduler_, rdy_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}),
      padApuPort_(pad_, apu_),
      pad2Line_(joypads_[1]),
      inputPort_(padApuPort_),
      keyboard_(scheduler_, CPU_TICKS_PER_CYCLE, BungBoard::identify(bios) == BungBoard::Bios::Kw3000 ? BungBoard::KW3000_KEYBOARD_HALF_PERIOD : logic::hardware::KeyboardBung::HALF_PERIOD_CYCLES),
      floppy_(floppyDrive != nullptr ? std::move(floppyDrive) : std::make_shared<logic::hardware::StandardFloppyDrive>()),
      fdc_(scheduler_, ignoredInterrupts_, MASTER_CLOCK_HZ, *floppy_),
      speech_(scheduler_, MASTER_CLOCK_HZ, logic::hardware::SpeechLpc::Variant::Bung),
      mmc1_(scheduler_, CPU_TICKS_PER_CYCLE),
      mmc2_(logic::hardware::mapper_chips::Mmc2::Model::Mmc2),
      mmc3_(irq_),
      printer_(printerOutput != nullptr ? std::make_unique<logic::hardware::PrinterEscp>(scheduler_, *printerOutput, hardware::printerTimeoutTicks(MASTER_CLOCK_HZ)) : nullptr),
      board_(std::move(bios), scheduler_, irq_, ppu_, fdc_.controller(), *floppy_, speech_.chip(), keyboard_, mouse_, BungBoard::GameChips{mmc1_, mmc2_, mmc3_}, printer_.get(),
             [this](std::uint16_t address) { return ram_.read(address); }, static_cast<hw::MasterTime>(logic::hardware::Ppu2c02::DOTS_PER_SCANLINE) * PPU_TICKS_PER_DOT, CPU_TICKS_PER_CYCLE),
      cpu_(cpuBus_, scheduler_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}, irq_, nmi_, rdy_),
      debug_(cpuBus_, cpu_) {
  debug_.setVideoPosition([this] { return ppu_.positionAt(scheduler_.now()); });
  board_.setVideoModeHandler([this](bool ntsc) { setVideoMode(ntsc); });
  cpuBus_.mount(0x0000, 0x1FFF, ramDevice_);
  cpuBus_.mount(0x2000, 0x3FFF, board_.ppuPort());
  cpuBus_.mount(0x4000, 0x4013, apu_);
  cpuBus_.mount(0x4014, 0x4014, dma_);
  cpuBus_.mount(0x4015, 0x4015, apu_);
  debug_.setAudioDebug(&apu_);
  inputPort_.setLayers({&pad2Line_});
  cpuBus_.mount(0x4016, 0x4017, inputPort_);
  cpuBus_.mount(0x4100, 0xFFFF, board_.cpuSide());

  ppuBus_.mount(0x0000, 0x3EFF, board_.videoSide());

  pad_.port(0).plug(&joypads_[0]);
  /* 驱动程序不发换行，把行距调成一行点阵，靠回车让纸前进。 */
  if (printer_ != nullptr) printer_->setAutoLineFeed(true);
  floppy_->attach(this, floppyActivity == nullptr ? std::function<void(bool)>() : [floppyActivity](bool on) { floppyActivity->motorChanged(0, on); });
}

BungMachine::~BungMachine() {
  /* 软驱在主机之外继续存在：只解除自己的接入，盘片留在里面。 */
  floppy_->detach(this);
}

void BungMachine::powerOn() {
  /* 时钟先归零并丢弃旧事件，各设备复位时再登记自己的事件；CPU 最后复位，复位序列会推进时钟。 */
  scheduler_.reset();
  setVideoMode(false);
  ram_.fill(0);
  keyboard_.reset(true);
  mouse_.reset();
  mouseMotion_.reset();
  fdc_.reset(true);
  speech_.reset(true);
  if (printer_ != nullptr) printer_->reset();
  apu_.reset(true);
  dma_.reset(true);
  ppu_.reset(true);
  cartridgeIrq_.set(false);
  board_.reset(true);
  board_.startFrameClock();
  poweredOn_ = true;
  debug_.clearStopState();
  cpu_.reset(true);
  debug_.discardPendingHit();
}

void BungMachine::powerOff() {
  poweredOn_ = false;
  board_.stopFrameClock();
}

void BungMachine::softReset() {
  if (!poweredOn_) return;
  /*
   * 复位线只到处理器、PPU、APU 与 DMA；主板、
   * 键盘与软驱控制器保持原样，处理器按现在的映射取复位向量。
   */
  apu_.reset(false);
  dma_.reset(false);
  ppu_.reset(false);
  board_.reset(false);
  if (printer_ != nullptr) printer_->reset();
  board_.startFrameClock();
  cpu_.reset(false);
  debug_.clearStopState();
}

void BungMachine::setVideoMode(bool ntsc) {
  if (ntsc_ == ntsc) return;
  ntsc_ = ntsc;
  ppu_.setTiming(ntsc ? NTSC_SCANLINES_PER_FRAME : dendyScanlines(), ntsc ? NTSC_VBLANK_LINE : dendyVblankLine(), ntsc);
  apu_.setCpuFrequency((ntsc ? NTSC_MASTER_CLOCK_HZ : MASTER_CLOCK_HZ) / static_cast<double>(CPU_TICKS_PER_CYCLE));
}

void BungMachine::run(hw::MasterTime ticks) {
  if (!poweredOn_ || ticks <= 0) return;
  const hw::MasterTime cycles = (ticks + CPU_TICKS_PER_CYCLE - 1) / CPU_TICKS_PER_CYCLE;
  cpu_.run(static_cast<std::uint32_t>(cycles));
  ppu_.catchUp(scheduler_.now());
  apu_.catchUp(scheduler_.now());
}

void BungMachine::runFrame() {
  if (!poweredOn_) return;
  const std::uint64_t target = ppu_.frameCount() + 1;
  while (ppu_.frameCount() < target) {
    if (debug_.stopAtExecuteBreakpoint()) return;
    debug_.beforeInstruction();
    cpu_.run(1);
    ppu_.catchUp(scheduler_.now());
    if (debug_.hasPendingHit()) return;
  }
  apu_.catchUp(scheduler_.now());
}

void BungMachine::takeAudio(std::vector<float>& samples) {
  if (poweredOn_) apu_.catchUp(scheduler_.now());
  apu_.takeAudio(samples);
  speech_.mixInto(samples);
  board_.mixVoiceInto(samples);
}

void BungMachine::setButtons(unsigned port, std::uint8_t buttons) {
  if (port >= joypads_.size()) throw shared::CoreError(hw::ERROR_PORT_NOT_FOUND, "手柄口只有 2 个，编号为 0 与 1");
  joypads_[port].setButtons(ports_.padPlugged(port) ? buttons : 0);
}

/** 手柄口上不是手柄时按键不再送进去；并口上没有打印机时并口读到没有打印机。 */
void BungMachine::setPortDevice(std::string_view port, std::string_view device) {
  if (port != hw::PORT_PAD1 && port != hw::PORT_PAD2 && port != hw::PORT_PARALLEL) return;
  ports_.set(port, device);
  for (unsigned index = 0; index < joypads_.size(); ++index) {
    if (!ports_.padPlugged(index)) joypads_[index].setButtons(0);
  }
  if (printer_ != nullptr) printer_->setConnected(ports_.has(hw::DEVICE_PRINTER));
}

/* ---------------------------------------------------------------- 输入 */

void BungMachine::input(const hw::InputEvent& event) {
  if (const auto* key = std::get_if<hw::KeyInput>(&event)) {
    /* 键位表里没有的键丢弃。 */
    if (const auto scanCode = logic::hardware::KeyboardBung::scanCodeFor(key->code)) keyboard_.setKey(*scanCode, key->down);
  } else if (const auto* mouse = std::get_if<hw::MouseInput>(&event)) {
    applyMouse(*mouse);
  }
}

void BungMachine::applyMouse(const hw::MouseInput& mouse) {
  const std::optional<hardware::MouseStep> step = mouseMotion_.take(mouse);
  if (!step) return;
  std::uint8_t buttons = 0;
  if (step->left) buttons = static_cast<std::uint8_t>(buttons | logic::hardware::MouseBung::BUTTON_LEFT);
  if (step->right) buttons = static_cast<std::uint8_t>(buttons | logic::hardware::MouseBung::BUTTON_RIGHT);
  if (step->middle) buttons = static_cast<std::uint8_t>(buttons | logic::hardware::MouseBung::BUTTON_MIDDLE);
  mouse_.move(step->dx, step->dy, buttons);
}

/* ---------------------------------------------------------------- 存档与读档 */

namespace {

/** 存档里主机型号的名字。 */
constexpr std::string_view BUNG_STATE_MACHINE = "bung";

}  /* namespace */

/**
 * 存档的写入顺序与读档的读取顺序必须一致：先是主机的型号、制式、
 * 时钟与盘片身份，再是软驱的机械状态、信号线、总线、各片与部件，最后是 CPU；
 * 盘片的内容不在存档里，存的是它的身份（大小与来源），读档时不是同一张就从原来的文件放回去；
 * 打印机进行中的页也不存。
 */
std::vector<std::uint8_t> BungMachine::saveState() const {
  if (!poweredOn_) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "主机没有通电，不能存档");
  hw::StateWriter out;
  out.section(hw::stateTag("BNGM"));
  out.text(std::string(BUNG_STATE_MACHINE));
  out.boolean(ntsc_);
  out.i64(scheduler_.now());
  out.u64(scheduler_.nextEventId());
  saveFloppyIdentity(out, *floppy_);
  saveFloppyMechanics(out, *floppy_);
  irq_.saveState(out);
  nmi_.saveState(out);
  rdy_.saveState(out);
  cpuBus_.saveState(out);
  ppuBus_.saveState(out);
  ram_.saveState(out);
  apu_.saveState(out);
  ppu_.saveState(out);
  dma_.saveState(out);
  for (const auto& joypad : joypads_) joypad.saveState(out);
  keyboard_.saveState(out);
  mouse_.saveState(out);
  fdc_.controller().saveState(out);
  speech_.saveState(out);
  mmc1_.saveState(out);
  mmc2_.saveState(out);
  mmc3_.saveState(out);
  board_.saveState(out);
  cpu_.saveState(out);
  return out.take();
}

void BungMachine::loadState(std::span<const std::uint8_t> state) {
  hw::StateReader in(state);
  in.section(hw::stateTag("BNGM"));
  if (in.text() != BUNG_STATE_MACHINE) throw hw::StateReader::corrupt("存档不是邦谷的存档");
  const bool ntsc = in.boolean();
  const hw::MasterTime now = in.i64();
  const hw::EventId nextEventId = in.u64();
  /* 盘片身份的检查在改动任何状态之前。 */
  checkFloppyIdentity(in, *floppy_, "软驱");
  /* 进行中的页不存：时钟恢复前先让打印机复位，它此时还能取消自己登记的超时事件。 */
  if (printer_ != nullptr) printer_->reset();
  /* 制式先按存档换好（APU 的采样频率由它定），PPU 的帧长由 PPU 自己的存档恢复。 */
  setVideoMode(ntsc);
  scheduler_.restoreClock(now, nextEventId);
  loadFloppyMechanics(in, *floppy_);
  irq_.loadState(in);
  nmi_.loadState(in);
  rdy_.loadState(in);
  cpuBus_.loadState(in);
  ppuBus_.loadState(in);
  ram_.loadState(in);
  apu_.loadState(in);
  ppu_.loadState(in);
  dma_.loadState(in);
  for (auto& joypad : joypads_) joypad.loadState(in);
  keyboard_.loadState(in);
  mouse_.loadState(in);
  fdc_.controller().loadState(in);
  speech_.loadState(in);
  mmc1_.loadState(in);
  mmc2_.loadState(in);
  mmc3_.loadState(in);
  board_.loadState(in);
  cpu_.loadState(in);
  in.finish();
  mouseMotion_.reset();
  poweredOn_ = true;
  debug_.clearStopState();
  debug_.discardPendingHit();
}

/* ---------------------------------------------------------------- 调试接口 */

std::vector<hw::MemorySpace> BungMachine::memorySpaces() const {
  return {
      {"cpu", "CPU 总线 $0000-$FFFF：读不产生副作用，寄存器类地址读出 0；写经真实的总线，与 CPU 写一样有副作用", CPU_SPACE_SIZE, true},
      {"ppu", "PPU 总线 $0000-$3FFF：图案区是字符 RAM，$2000 起是名称表，$3F00 起是调色板；读不产生副作用", PPU_SPACE_SIZE, true},
      {"board.ram", "内部 RAM（2K，$0000-$1FFF 每 2K 镜像一次）", INTERNAL_RAM_SIZE, true},
      {"board.rom", "BIOS ROM（只读，不含 iNES 文件头；邦谷博士 PC Jr. 是 32K，KW2000、KW3000 是 128K）", board_.rom().size(), false},
      {"board.programRam", "程序 RAM（512K，装载模式与系统模式用）", BungBoard::PROGRAM_RAM_SIZE, true},
      {"board.gameRam", "游戏程序 RAM（1MB，软盘游戏开始运行时由程序 RAM 复制而来）", BungBoard::GAME_RAM_SIZE, true},
      {"board.saveRam", "存档 RAM（32K，8K 一页接到 $6000）", BungBoard::SAVE_RAM_SIZE, true},
      {"board.boardRam", "主板 RAM（8K，$4000-$5FFF 里没有别的用途的地址读写这里）", BungBoard::BOARD_RAM_SIZE, true},
      {"board.characterRam", "字符 RAM（512K，按 1K 页接到图案区，也可以接到名称表）", BungBoard::CHARACTER_RAM_SIZE, true},
      {"board.smallCharacterRam", "小字符 RAM（32K，只给没有字符数据的 mapper 游戏）", BungBoard::SMALL_CHARACTER_RAM_SIZE, true},
      {"board.nametable", "名称表显存（4K，四个 1K 页）", BungBoard::NAMETABLE_SIZE, true},
      {"board.tileBanks", "每个名称表字节所属的字符页（外部锁存的记录，4K，只用前 2K）", BungBoard::TILE_BANK_TABLE_SIZE, true},
      {"chip.oam", "PPU 的精灵属性存储（OAM）", OAM_SIZE, true},
      {"chip.palette", "PPU 的调色板（32 字节，$3F10、$3F14、$3F18、$3F1C 是 $3F00、$3F04、$3F08、$3F0C 的镜像，这里是未镜像的存储）", PALETTE_SIZE, true},
  };
}

void BungMachine::readMemory(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) {
  const auto copyFrom = [&](const std::vector<std::uint8_t>& bytes, std::size_t size) {
    checkRange(space, size, address, out.size());
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(address), out.size(), out.begin());
  };
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, out.size());
    for (std::size_t index = 0; index < out.size(); ++index) out[index] = cpuBus_.peek(static_cast<std::uint16_t>(address + index));
  } else if (space == "ppu") {
    checkRange(space, PPU_SPACE_SIZE, address, out.size());
    for (std::size_t index = 0; index < out.size(); ++index) {
      const auto target = static_cast<std::uint16_t>(address + index);
      out[index] = target < 0x3F00U ? ppuBus_.peek(target) : ppu_.palette()[paletteSlot(target)];
    }
  } else if (space == "board.ram") {
    checkRange(space, INTERNAL_RAM_SIZE, address, out.size());
    ram_.readBlock(address, out);
  } else if (space == "board.rom") {
    copyFrom(board_.rom(), board_.rom().size());
  } else if (space == "board.programRam") {
    copyFrom(board_.programRam(), BungBoard::PROGRAM_RAM_SIZE);
  } else if (space == "board.gameRam") {
    copyFrom(board_.gameRam(), BungBoard::GAME_RAM_SIZE);
  } else if (space == "board.saveRam") {
    copyFrom(board_.saveRam(), BungBoard::SAVE_RAM_SIZE);
  } else if (space == "board.boardRam") {
    copyFrom(board_.boardRam(), BungBoard::BOARD_RAM_SIZE);
  } else if (space == "board.characterRam") {
    copyFrom(board_.characterRam(), BungBoard::CHARACTER_RAM_SIZE);
  } else if (space == "board.smallCharacterRam") {
    copyFrom(board_.smallCharacterRam(), BungBoard::SMALL_CHARACTER_RAM_SIZE);
  } else if (space == "board.nametable") {
    checkRange(space, BungBoard::NAMETABLE_SIZE, address, out.size());
    std::copy_n(board_.nametable().begin() + address, out.size(), out.begin());
  } else if (space == "board.tileBanks") {
    checkRange(space, BungBoard::TILE_BANK_TABLE_SIZE, address, out.size());
    std::copy_n(board_.tileBanks().begin() + address, out.size(), out.begin());
  } else if (space == "chip.oam") {
    checkRange(space, OAM_SIZE, address, out.size());
    std::copy_n(ppu_.oam().begin() + address, out.size(), out.begin());
  } else if (space == "chip.palette") {
    checkRange(space, PALETTE_SIZE, address, out.size());
    std::copy_n(ppu_.palette().begin() + address, out.size(), out.begin());
  } else {
    unknownSpace(space);
  }
}

void BungMachine::writeMemory(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) {
  /* 调试写入不触发读写断点，也不进记录。 */
  const CpuDebugKit::Suspend suspend(debug_, true);
  const auto copyTo = [&](std::vector<std::uint8_t>& target, std::size_t size) {
    checkRange(space, size, address, bytes.size());
    std::copy(bytes.begin(), bytes.end(), target.begin() + static_cast<std::ptrdiff_t>(address));
  };
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) cpuBus_.write(static_cast<std::uint16_t>(address + index), bytes[index]);
  } else if (space == "ppu") {
    checkRange(space, PPU_SPACE_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) {
      const auto target = static_cast<std::uint16_t>(address + index);
      if (target < 0x3F00U) {
        ppuBus_.write(target, bytes[index]);
      } else {
        ppu_.pokePalette(paletteSlot(target), bytes[index]);
      }
    }
  } else if (space == "board.ram") {
    checkRange(space, INTERNAL_RAM_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) ram_.write(address + index, bytes[index]);
  } else if (space == "board.rom") {
    throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 board.rom 是只读的");
  } else if (space == "board.programRam") {
    copyTo(board_.programRam(), BungBoard::PROGRAM_RAM_SIZE);
  } else if (space == "board.gameRam") {
    copyTo(board_.gameRam(), BungBoard::GAME_RAM_SIZE);
  } else if (space == "board.saveRam") {
    copyTo(board_.saveRam(), BungBoard::SAVE_RAM_SIZE);
  } else if (space == "board.boardRam") {
    copyTo(board_.boardRam(), BungBoard::BOARD_RAM_SIZE);
  } else if (space == "board.characterRam") {
    copyTo(board_.characterRam(), BungBoard::CHARACTER_RAM_SIZE);
  } else if (space == "board.smallCharacterRam") {
    copyTo(board_.smallCharacterRam(), BungBoard::SMALL_CHARACTER_RAM_SIZE);
  } else if (space == "board.nametable") {
    checkRange(space, BungBoard::NAMETABLE_SIZE, address, bytes.size());
    std::copy(bytes.begin(), bytes.end(), board_.nametable().begin() + address);
  } else if (space == "board.tileBanks") {
    checkRange(space, BungBoard::TILE_BANK_TABLE_SIZE, address, bytes.size());
    std::copy(bytes.begin(), bytes.end(), board_.tileBanks().begin() + address);
  } else if (space == "chip.oam") {
    checkRange(space, OAM_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) ppu_.pokeOam(address + index, bytes[index]);
  } else if (space == "chip.palette") {
    checkRange(space, PALETTE_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) ppu_.pokePalette(address + index, bytes[index]);
  } else {
    unknownSpace(space);
  }
}

hw::AddressTarget BungMachine::resolve(std::string_view space, std::uint32_t address) const {
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, 1);
    if (address < 0x2000U) return {"ram", "board.ram", address & (INTERNAL_RAM_SIZE - 1), "内部 RAM，$0000-$1FFF 每 2K 镜像一次"};
    if (address < 0x4000U) return {"register", "chip.ppu", address & 7U, "PPU 寄存器，$2000-$3FFF 每 8 字节镜像一次"};
    if (address == 0x4014U) return {"register", "chip.dma", 0, "精灵 DMA"};
    if (address <= 0x4013U || address == 0x4015U) return {"register", "chip.apu", address - 0x4000U, "APU 寄存器"};
    if (address <= 0x4017U) return {"register", "chip.input", address - 0x4016U, "手柄 1（写 $4017 同时属于 APU 的帧计数器）"};
    const BungBoard::CpuLocation where = board_.locate(static_cast<std::uint16_t>(address));
    switch (where.kind) {
      case BungBoard::CpuLocation::Kind::Register:
        return {"register", "board.registers", where.offset, "整机寄存器（$4180-$41BF）"};
      case BungBoard::CpuLocation::Kind::BoardRam:
        return {"ram", "board.boardRam", where.offset, "主板 RAM"};
      case BungBoard::CpuLocation::Kind::Rom:
        return {"rom", "board.rom", where.offset, "BIOS ROM"};
      case BungBoard::CpuLocation::Kind::ProgramRam:
        return {"ram", "board.programRam", where.offset, "程序 RAM"};
      case BungBoard::CpuLocation::Kind::GameRam:
        return {"ram", "board.gameRam", where.offset, "游戏程序 RAM"};
      case BungBoard::CpuLocation::Kind::SaveRam:
        return {"ram", "board.saveRam", where.offset, "存档 RAM"};
      case BungBoard::CpuLocation::Kind::None:
        break;
    }
    return {"none", "", 0, "没有设备，读到总线上最近的值"};
  }
  if (space == "ppu") {
    checkRange(space, PPU_SPACE_SIZE, address, 1);
    if (address >= 0x3F00U) return {"ram", "chip.palette", paletteSlot(address), "调色板（每 32 字节镜像一次）"};
    const BungBoard::VideoLocation where = board_.locateVideo(static_cast<std::uint16_t>(address));
    const char* area = address < 0x2000U ? "图案区" : "名称表";
    switch (where.kind) {
      case BungBoard::VideoLocation::Kind::CharacterRam:
        return {"ram", "board.characterRam", where.offset, std::string(area) + "，字符 RAM"};
      case BungBoard::VideoLocation::Kind::SmallCharacterRam:
        return {"ram", "board.smallCharacterRam", where.offset, std::string(area) + "，小字符 RAM"};
      case BungBoard::VideoLocation::Kind::Nametable:
        break;
    }
    return {"ram", "board.nametable", where.offset, std::string(area) + "，名称表显存"};
  }
  unknownSpace(space);
}

std::vector<std::string> BungMachine::stateModules() const { return {"cpu", "ppu", "board"}; }

std::vector<hw::StateField> BungMachine::readState(std::string_view module) const {
  if (module == "cpu") return debug_.readCpuState();
  if (module == "ppu") {
    return {field("scanline", ppu_.scanline(), "当前扫描线（0 到 311，311 是预渲染行）"),
            field("dot", ppu_.dot(), "当前点（0 到 340）"),
            field("frame", static_cast<std::int64_t>(ppu_.frameCount()), "已完成的帧数"),
            field("vramAddress", ppu_.vramAddress(), "当前的显存地址 v（15 位）"),
            field("tempAddress", ppu_.tempAddress(), "临时显存地址 t（15 位）"),
            field("fineX", ppu_.fineX(), "精细 X 滚动（0 到 7）"),
            field("writeToggle", ppu_.writeToggle() ? 1 : 0, "写锁存 w"),
            field("vblank", ppu_.vblankFlag() ? 1 : 0, "vblank 标志"),
            field("spriteZeroHit", ppu_.spriteZeroHit() ? 1 : 0, "精灵 0 命中标志"),
            field("spriteOverflow", ppu_.spriteOverflow() ? 1 : 0, "精灵溢出标志"),
            field("control", ppu_.control(), "$2000 的值"),
            field("mask", ppu_.mask(), "$2001 的值"),
            field("status", ppu_.status(), "$2002 的当前取值（位 7 垂直消隐、位 6 精灵 0 命中、位 5 精灵溢出）")};
  }
  if (module == "board") {
    std::vector<hw::StateField> fields = {field("loadMode", board_.loadMode() ? 1 : 0, "装载模式：BIOS 还没有写 $42FC-$42FF 交出机器"),
                                          field("diskGame", board_.diskGame() ? 1 : 0, "软盘里的游戏已经接管机器"),
                                          field("diskType", board_.diskType(), "软盘的种类（0 未知、1 自带游戏、2 DOS、3 视窗）"),
                                          field("counter", board_.counterValue(), "周期计数器（$41A1、$41A2）"),
                                          field("counterIrqPending", board_.counterIrqPending() ? 1 : 0, "周期计数的 IRQ 请求"),
                                          field("keyboardState", keyboard_.state(), "键盘接口状态机的状态"),
                                          field("keyboardQueued", static_cast<std::int64_t>(keyboard_.queued()), "键盘等着发的字节数")};
    const auto& registers = board_.registers();
    for (std::size_t index = 0; index < registers.size(); ++index) {
      char name[16];
      std::snprintf(name, sizeof(name), "r%04X", static_cast<unsigned>(0x4180 + index));
      fields.push_back(field(name, registers[index], "整机寄存器"));
    }
    return fields;
  }
  throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
}

void BungMachine::writeState(std::string_view module, std::span<const hw::StateField> fields) {
  if (module == "ppu" || module == "board") throw shared::CoreError(hw::ERROR_INVALID_STATE, std::string(module) + " 的状态只读");
  if (module != "cpu") throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
  debug_.writeCpuState(fields);
}

hw::StepResult BungMachine::step(hw::StepUnit unit, std::uint64_t count, bool stopAtBreakpoints) {
  if (!poweredOn_ || count == 0) return {};
  const hw::StepResult result = debug_.step(unit, count, stopAtBreakpoints,
                                            {[&] {
                                               cpu_.run(1);
                                               ppu_.catchUp(scheduler_.now());
                                             },
                                             [&] { return cpu_.registers().cycles; }, [&] { return ppu_.frameCount(); }, [&] { return ppu_.scanline(); }});
  apu_.catchUp(scheduler_.now());
  return result;
}

}  /* namespace ember::bootstrap */
