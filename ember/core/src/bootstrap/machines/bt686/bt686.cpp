/*
 * ------------------------------------------------------------------------
 * 名称：bt686.cpp
 * 说明：主机型号 bt686（八通 BT-686 学习机）的装配、电源、运行、输入与调试接口。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/bt686/bt686.hpp"

#include <algorithm>
#include <string>
#include <variant>

#include "bootstrap/hardware/media-identity.hpp"
#include "bootstrap/hardware/peripheral-timing.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/state-stream.hpp"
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
/** 打印机就绪线读 $4017 的位 0；磁带输入读 $4016 的位 1。 */
constexpr std::uint8_t PRINTER_READY_BIT = 0x01;
constexpr std::uint8_t TAPE_INPUT_BIT = 0x02;

/** 调色板的存储下标：$3F10、$3F14、$3F18、$3F1C 镜像 $3F00、$3F04、$3F08、$3F0C。 */
std::size_t paletteSlot(std::uint32_t address) {
  std::size_t index = address & 0x1FU;
  if ((index & 0x13U) == 0x10U) index &= ~std::size_t{0x10U};
  return index;
}

/** 槽 index + 2 里的 ROM 卡在调试里的空间名：board.slot2、board.slot3。 */
std::string slotSpace(std::size_t index) { return "board.slot" + std::to_string(index + 2); }

bool isSlotSpace(std::string_view space) { return space == "board.slot2" || space == "board.slot3"; }

std::size_t slotIndexOf(std::string_view space) { return space == "board.slot2" ? 0 : 1; }

}  /* namespace */

/* ---------------------------------------------------------------- 手柄与键盘口 */

hw::BusRead Bt686Machine::PrinterReadyLine::read(std::uint16_t address) {
  const bool ready = address == hardware::PORT_4017_ADDRESS && port_.busyN();
  return ready ? hw::driveBus(PRINTER_READY_BIT, PRINTER_READY_BIT) : hw::releaseBus();
}

hw::BusRead Bt686Machine::TapeInputLine::read(std::uint16_t address) {
  if (address != hardware::PORT_4016_ADDRESS) return hw::releaseBus();
  return hw::driveBus(tape_.level() ? TAPE_INPUT_BIT : std::uint8_t{0}, TAPE_INPUT_BIT);
}

/* ---------------------------------------------------------------- 装配 */

Bt686Machine::Bt686Machine(std::vector<std::uint8_t> rom, std::shared_ptr<logic::hardware::TapeDeck> tapeDeck, hw::PrinterOutput* printerOutput, hw::FloppyActivity* floppyActivity,
                           std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive, const hw::SlotCardConfig& cards)
    : cartridgeIrq_(irq_),
      ram_(INTERNAL_RAM_SIZE),
      ramDevice_(ram_),
      apu_(cpuBus_, scheduler_, irq_, rdy_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}, MASTER_CLOCK_HZ / static_cast<double>(CPU_TICKS_PER_CYCLE), false),
      /* $2006 装入 v 之后总线上出现的名称表地址也决定分带的当前带；回调只在渲染时调用，那时主板已经建好。 */
      ppu_(scheduler_, ppuBus_, nmi_, hw::ClockDomain{PPU_TICKS_PER_DOT}, 0,
           [this] {
             logic::hardware::Ppu2c02::Options options{SCANLINES_PER_FRAME, false, VBLANK_LINE};
             options.addressLoaded = [this](std::uint16_t address) { board_.onVideoAddressLoaded(address); };
             return options;
           }()),
      dma_(cpuBus_, scheduler_, rdy_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}),
      padApuPort_(pad_, apu_),
      keyboardLines_(keyboard_),
      floppy_(floppyDrive != nullptr ? std::move(floppyDrive) : std::make_shared<logic::hardware::StandardFloppyDrive>()),
      tapeDeck_(tapeDeck != nullptr ? std::move(tapeDeck) : std::make_shared<logic::hardware::TapeDeck>()),
      fdc_(scheduler_, ignoredInterrupts_, MASTER_CLOCK_HZ, *floppy_),
      speech_(scheduler_, MASTER_CLOCK_HZ, logic::hardware::SpeechLpc::Variant::Yuxing),
      printer_(printerOutput != nullptr ? std::make_unique<logic::hardware::PrinterEscp>(scheduler_, *printerOutput, hardware::printerTimeoutTicks(MASTER_CLOCK_HZ)) : nullptr),
      parallel_(printer_ != nullptr ? static_cast<hw::ParallelPort&>(*printer_) : static_cast<hw::ParallelPort&>(nullParallel_)),
      printerReadyLine_(parallel_),
      tapeInputLine_(*tapeDeck_),
      inputPort_(padApuPort_),
      board_(std::move(rom), fdc_.controller(), speech_.chip(), parallel_, cards),
      cpu_(cpuBus_, scheduler_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}, irq_, nmi_, rdy_),
      debug_(cpuBus_, cpu_) {
  debug_.setVideoPosition([this] { return ppu_.positionAt(scheduler_.now()); });
  cpuBus_.mount(0x0000, 0x1FFF, ramDevice_);
  cpuBus_.mount(0x2000, 0x3FFF, ppu_);
  cpuBus_.mount(0x4000, 0x4013, apu_);
  cpuBus_.mount(0x4014, 0x4014, dma_);
  cpuBus_.mount(0x4015, 0x4015, apu_);
  debug_.setAudioDebug(&apu_);
  inputPort_.setLayers({&keyboardLines_, &tapeInputLine_, &printerReadyLine_});
  cpuBus_.mount(0x4016, 0x4017, inputPort_);
  cpuBus_.mount(0x4020, 0xFFFF, board_.cpuSide());

  ppuBus_.mount(0x0000, 0x3EFF, board_.videoSide());

  for (unsigned index = 0; index < joypads_.size(); ++index) pad_.port(index).plug(&joypads_[index]);
  keyboard_.setLayout(logic::hardware::KeyboardSubor::Layout::FullAltAtPause);
  floppy_->attach(this, floppyActivity == nullptr ? std::function<void(bool)>() : [floppyActivity](bool on) { floppyActivity->motorChanged(0, on); });
}

Bt686Machine::~Bt686Machine() {
  /* 软驱与磁带机在主机之外继续存在：只解除自己的接入，盘片与磁带留在里面。 */
  floppy_->detach(this);
  try {
    tapeDeck_->unbind(scheduler_);
  } catch (...) {
    /* 析构时无法再报告，录音文件保留已写入的部分。 */
  }
}

void Bt686Machine::powerOn() {
  /* 磁带机先从旧时钟上解除（先停止，录音在这里写完）。 */
  tapeDeck_->unbind(scheduler_);
  /* 时钟先归零并丢弃旧事件，各设备复位时再登记自己的事件；CPU 最后复位，复位序列会推进时钟。 */
  scheduler_.reset();
  /* 磁带机在时钟归零之后再接上，它的时间基准才随时钟一起归零。 */
  tapeDeck_->bind(scheduler_, MASTER_CLOCK_HZ);
  tapeDeck_->setAudioRate(logic::hardware::Apu2a03::SAMPLE_RATE);
  ram_.fill(0);
  keyboard_.reset();
  keyboard_.releaseAll();
  fdc_.reset(true);
  speech_.reset(true);
  parallel_.reset();
  apu_.reset(true);
  dma_.reset(true);
  ppu_.reset(true);
  cartridgeIrq_.set(false);
  board_.reset(true);
  poweredOn_ = true;
  debug_.clearStopState();
  cpu_.reset(true);
  debug_.discardPendingHit();
}

void Bt686Machine::powerOff() {
  poweredOn_ = false;
  /* 断电时磁带机停止并断开，磁带留在里面。 */
  tapeDeck_->unbind(scheduler_);
}

void Bt686Machine::softReset() {
  if (!poweredOn_) return;
  keyboard_.reset();
  fdc_.reset(false);
  speech_.reset(false);
  apu_.reset(false);
  dma_.reset(false);
  ppu_.reset(false);
  board_.reset(false);
  cpu_.reset(false);
  debug_.clearStopState();
}

void Bt686Machine::run(hw::MasterTime ticks) {
  if (!poweredOn_ || ticks <= 0) return;
  const hw::MasterTime cycles = (ticks + CPU_TICKS_PER_CYCLE - 1) / CPU_TICKS_PER_CYCLE;
  cpu_.run(static_cast<std::uint32_t>(cycles));
  ppu_.catchUp(scheduler_.now());
  apu_.catchUp(scheduler_.now());
}

void Bt686Machine::runFrame() {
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

void Bt686Machine::takeAudio(std::vector<float>& samples) {
  if (poweredOn_) apu_.catchUp(scheduler_.now());
  apu_.takeAudio(samples);
  speech_.mixInto(samples);
  tapeDeck_->mixAudio(samples);
}

void Bt686Machine::setButtons(unsigned port, std::uint8_t buttons) {
  if (port >= joypads_.size()) throw shared::CoreError(hw::ERROR_PORT_NOT_FOUND, "手柄口只有 2 个，编号为 0 与 1");
  joypads_[port].setButtons(ports_.padPlugged(port) ? buttons : 0);
}

/** 手柄口上不是手柄时按键不再送进去；并口上没有打印机时并口读到没有打印机（手柄口 2 随之不再被占用）。 */
void Bt686Machine::setPortDevice(std::string_view port, std::string_view device) {
  if (port != hw::PORT_PAD1 && port != hw::PORT_PAD2 && port != hw::PORT_PARALLEL) return;
  ports_.set(port, device);
  for (unsigned index = 0; index < joypads_.size(); ++index) {
    if (!ports_.padPlugged(index)) joypads_[index].setButtons(0);
  }
  if (printer_ != nullptr) printer_->setConnected(ports_.has(hw::DEVICE_PRINTER));
}

void Bt686Machine::input(const hw::InputEvent& event) {
  /* 键位表里没有的键与鼠标事件丢弃。 */
  if (const auto* key = std::get_if<hw::KeyInput>(&event)) keyboard_.setKey(key->code, key->down);
}

/* ---------------------------------------------------------------- 存档与读档 */

namespace {

/** 存档里主机型号的名字。 */
constexpr std::string_view BT686_STATE_MACHINE = "bt686";

}  /* namespace */

/**
 * 存档的写入顺序与读档的读取顺序必须一致：先是主机的型号、时钟与盘片身份，
 * 再是软驱的机械状态、信号线、总线、各片与部件，最后是 CPU；
 * 盘片与磁带的内容不在存档里，存的是它们的身份，读档时不是同一份就从原来的文件放回去；
 * 扩展槽里的 ROM 卡存的是文件名与内容的 CRC-32（见 Bt686Board）；打印机进行中的页不存。
 */
std::vector<std::uint8_t> Bt686Machine::saveState() const {
  if (!poweredOn_) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "主机没有通电，不能存档");
  hw::StateWriter out;
  out.section(hw::stateTag("BT6M"));
  out.text(std::string(BT686_STATE_MACHINE));
  out.u8(static_cast<std::uint8_t>(board_.board()));
  out.i64(scheduler_.now());
  out.u64(scheduler_.nextEventId());
  saveFloppyIdentity(out, *floppy_);
  saveTapeIdentity(out, *tapeDeck_);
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
  for (const logic::hardware::Joypad& joypad : joypads_) joypad.saveState(out);
  keyboard_.saveState(out);
  fdc_.controller().saveState(out);
  speech_.saveState(out);
  board_.saveState(out);
  cpu_.saveState(out);
  return out.take();
}

void Bt686Machine::loadState(std::span<const std::uint8_t> state) {
  hw::StateReader in(state);
  in.section(hw::stateTag("BT6M"));
  if (in.text() != BT686_STATE_MACHINE) throw hw::StateReader::corrupt("存档不是八通 BT-686 的存档");
  if (in.u8() != static_cast<std::uint8_t>(board_.board())) throw hw::StateReader::corrupt("八通的主板（旧主板还是新主板）与存档不同");
  const hw::MasterTime now = in.i64();
  const hw::EventId nextEventId = in.u64();
  /* 盘片身份的检查在改动任何状态之前。 */
  checkFloppyIdentity(in, *floppy_, "软驱");
  /* 进行中的页不存：时钟恢复前先让打印机复位，它此时还能取消自己登记的超时事件。 */
  parallel_.reset();
  /* 磁带机先从旧时钟上解除，时钟恢复后再按新时间接上（停止状态，磁带留在里面）。 */
  tapeDeck_->unbind(scheduler_);
  const TapeIdentity tape = loadTapeIdentity(in, *tapeDeck_);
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
  for (logic::hardware::Joypad& joypad : joypads_) joypad.loadState(in);
  keyboard_.loadState(in);
  fdc_.controller().loadState(in);
  speech_.loadState(in);
  board_.loadState(in);
  cpu_.loadState(in);
  in.finish();
  tapeDeck_->bind(scheduler_, MASTER_CLOCK_HZ);
  tapeDeck_->setAudioRate(logic::hardware::Apu2a03::SAMPLE_RATE);
  applyTapeIdentity(tape, *tapeDeck_);
  poweredOn_ = true;
  debug_.clearStopState();
  debug_.discardPendingHit();
}

/* ---------------------------------------------------------------- 调试接口 */

std::vector<hw::MemorySpace> Bt686Machine::memorySpaces() const {
  std::vector<hw::MemorySpace> spaces = {
      {"cpu", "CPU 总线 $0000-$FFFF：读不产生副作用，寄存器类地址读出 0；写经真实的总线，与 CPU 写一样有副作用", CPU_SPACE_SIZE, true},
      {"ppu", "PPU 总线 $0000-$3FFF：图案区是字符 RAM，$2000 起是名称表显存，$3F00 起是调色板；读不产生副作用", PPU_SPACE_SIZE, true},
      {"board.ram", "内部 RAM（2K，$0000-$1FFF 每 2K 镜像一次）", INTERNAL_RAM_SIZE, true},
      {"board.rom", "内置 ROM（512K，只读，不含 iNES 文件头）", Bt686Board::MASK_ROM_SIZE, false},
  };
  if (!board_.builtInSystem().empty()) spaces.push_back({"board.builtInSystem", "内置系统（新主板 BT040 的后半，512K，只读）", Bt686Board::BUILT_IN_SYSTEM_SIZE, false});
  for (std::size_t index = 0; index < Bt686Board::SLOT_COUNT; ++index) {
    const Bt686Board::Slot& slot = board_.slotCard(index);
    if (slot.kind == Bt686Board::Slot::Kind::Rom) spaces.push_back({slotSpace(index), "槽 " + std::to_string(index + 2) + " 里的 ROM 卡（只读，补 $FF 到 2 的幂）：" + slot.file, slot.rom.size(), false});
  }
  spaces.push_back({"board.memoryCard", "128K 内存卡的 RAM（插在槽里时才用）", Bt686Board::MEMORY_CARD_SIZE, true});
  spaces.push_back({"board.workRam", "工作 RAM（8K，$6000-$7FFF）", Bt686Board::WORK_RAM_SIZE, true});
  spaces.push_back({"board.characterRam", "字符 RAM（32K，8 个 4K 页）", Bt686Board::CHARACTER_RAM_SIZE, true});
  spaces.push_back({"board.nametable", "名称表显存（2K，按锁存器 3 镜像）", Bt686Board::NAMETABLE_SIZE, true});
  spaces.push_back({"chip.oam", "PPU 的精灵属性存储（OAM）", OAM_SIZE, true});
  spaces.push_back({"chip.palette", "PPU 的调色板（32 字节，$3F10、$3F14、$3F18、$3F1C 是 $3F00、$3F04、$3F08、$3F0C 的镜像，这里是未镜像的存储）", PALETTE_SIZE, true});
  return spaces;
}

void Bt686Machine::readMemory(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) {
  const auto copyFrom = [&](const auto& bytes) {
    checkRange(space, bytes.size(), address, out.size());
    std::copy_n(bytes.begin() + address, out.size(), out.begin());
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
    copyFrom(board_.rom());
  } else if (space == "board.builtInSystem" && !board_.builtInSystem().empty()) {
    copyFrom(board_.builtInSystem());
  } else if (isSlotSpace(space) && board_.slotCard(slotIndexOf(space)).kind == Bt686Board::Slot::Kind::Rom) {
    copyFrom(board_.slotCard(slotIndexOf(space)).rom);
  } else if (space == "board.memoryCard") {
    copyFrom(board_.memoryCard());
  } else if (space == "board.workRam") {
    copyFrom(board_.workRam());
  } else if (space == "board.characterRam") {
    copyFrom(board_.characterRam());
  } else if (space == "board.nametable") {
    copyFrom(board_.nametable());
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

void Bt686Machine::writeMemory(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) {
  /* 调试写入不触发读写断点，也不进记录。 */
  const CpuDebugKit::Suspend suspend(debug_, true);
  const auto copyTo = [&](auto& target) {
    checkRange(space, target.size(), address, bytes.size());
    std::copy(bytes.begin(), bytes.end(), target.begin() + address);
  };
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) cpuBus_.write(static_cast<std::uint16_t>(address + index), bytes[index]);
  } else if (space == "ppu") {
    checkRange(space, PPU_SPACE_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) {
      const auto target = static_cast<std::uint16_t>(address + index);
      if (target < 0x3F00U) ppuBus_.write(target, bytes[index]);
      else ppu_.pokePalette(paletteSlot(target), bytes[index]);
    }
  } else if (space == "board.ram") {
    checkRange(space, INTERNAL_RAM_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) ram_.write(address + index, bytes[index]);
  } else if (space == "board.rom" || space == "board.builtInSystem" || (isSlotSpace(space) && board_.slotCard(slotIndexOf(space)).kind == Bt686Board::Slot::Kind::Rom)) {
    throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 " + std::string(space) + " 是只读的");
  } else if (space == "board.memoryCard") {
    copyTo(board_.memoryCard());
  } else if (space == "board.workRam") {
    copyTo(board_.workRam());
  } else if (space == "board.characterRam") {
    copyTo(board_.characterRam());
  } else if (space == "board.nametable") {
    copyTo(board_.nametable());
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

hw::AddressTarget Bt686Machine::resolve(std::string_view space, std::uint32_t address) const {
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, 1);
    if (address < 0x2000U) return {"ram", "board.ram", address & (INTERNAL_RAM_SIZE - 1), "内部 RAM，$0000-$1FFF 每 2K 镜像一次"};
    if (address < 0x4000U) return {"register", "chip.ppu", address & 7U, "PPU 寄存器，$2000-$3FFF 每 8 字节镜像一次"};
    if (address == 0x4014U) return {"register", "chip.dma", 0, "精灵 DMA"};
    if (address <= 0x4013U || address == 0x4015U) return {"register", "chip.apu", address - 0x4000U, "APU 寄存器"};
    if (address <= 0x4017U) return {"register", "chip.input", address - 0x4016U, "手柄口、键盘、磁带输入（$4016 位 1）与打印机就绪线（$4017 位 0）；写 $4017 同时属于 APU 的帧计数器"};
    if (address < 0x4020U) return {"none", "", 0, "没有设备，读到总线上最近的值"};
    const Bt686Board::CpuLocation where = board_.locate(static_cast<std::uint16_t>(address));
    switch (where.kind) {
      case Bt686Board::CpuLocation::Kind::Register:
        if (address >= 0x4200U && address < 0x4208U) return {"register", "chip.fdc", address & 7U, "软驱控制器的写口（$4200 数据率、$4201 DOR、$4205 数据）"};
        if (address >= 0x4300U && address < 0x4308U) return {"register", "chip.fdc", address & 7U, "软驱控制器的读口（寄存器号是地址低 3 位）"};
        return {"register", "board.registers", where.offset, "主板寄存器（$4100-$411F 锁存器、$4500 页号、$4600 语音、$4700 打印字节）"};
      case Bt686Board::CpuLocation::Kind::Rom:
        return {"rom", "board.rom", where.offset, "内置 ROM"};
      case Bt686Board::CpuLocation::Kind::BuiltInSystem:
        return {"rom", "board.builtInSystem", where.offset, "内置系统"};
      case Bt686Board::CpuLocation::Kind::SlotCard:
        return {"rom", slotSpace(where.slot), where.offset, "槽 " + std::to_string(where.slot + 2) + " 里的 ROM 卡"};
      case Bt686Board::CpuLocation::Kind::MemoryCard:
        return {"ram", "board.memoryCard", where.offset, "128K 内存卡"};
      case Bt686Board::CpuLocation::Kind::WorkRam:
        return {"ram", "board.workRam", where.offset, "工作 RAM"};
      case Bt686Board::CpuLocation::Kind::OpenBus:
      case Bt686Board::CpuLocation::Kind::None:
        break;
    }
    return {"none", "", 0, "没有设备，读到总线上最近的值"};
  }
  if (space == "ppu") {
    checkRange(space, PPU_SPACE_SIZE, address, 1);
    if (address >= 0x3F00U) return {"ram", "chip.palette", paletteSlot(address), "调色板（每 32 字节镜像一次）"};
    bool isPattern = false;
    const std::size_t offset = board_.locateVideo(static_cast<std::uint16_t>(address), isPattern);
    if (isPattern) return {"ram", "board.characterRam", offset, "图案区，字符 RAM"};
    return {"ram", "board.nametable", offset, "名称表，主板的显存"};
  }
  unknownSpace(space);
}

std::vector<std::string> Bt686Machine::stateModules() const { return {"cpu", "ppu", "board"}; }

std::vector<hw::StateField> Bt686Machine::readState(std::string_view module) const {
  if (module == "cpu") return debug_.readCpuState();
  if (module == "ppu") {
    return {field("scanline", ppu_.scanline(), "当前扫描线（0 到 312，312 是预渲染行）"),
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
    std::vector<hw::StateField> fields;
    for (unsigned number = 0; number < 16; ++number) fields.push_back(field(("latch" + std::to_string(number)).c_str(), board_.latch(number) ? 1 : 0, "锁存器（$4100-$411F 访问时设置）：0-1 选 $8000-$FFFF 的来源，2 与旧主板的 11 分带，3 水平镜像，4 写窗口装入页号，5 内存卡的高 16K 固定，7 打印选通，新主板的 10 为 0 时槽 2 是内置系统"));
    fields.push_back(field("page", board_.pageRegister(), "$4500：32K 页号"));
    fields.push_back(field("band", board_.band(), "分带时的当前带（0 到 3）"));
    fields.push_back(field("printShift", board_.printShift(), "$4700 逐位移进来的打印字节"));
    fields.push_back(field("olderBoard", board_.board() == Bt686Board::Board::Older ? 1 : 0, "是旧主板"));
    return fields;
  }
  throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
}

void Bt686Machine::writeState(std::string_view module, std::span<const hw::StateField> fields) {
  if (module == "ppu" || module == "board") throw shared::CoreError(hw::ERROR_INVALID_STATE, std::string(module) + " 的状态只读");
  if (module != "cpu") throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
  debug_.writeCpuState(fields);
}

hw::StepResult Bt686Machine::step(hw::StepUnit unit, std::uint64_t count, bool stopAtBreakpoints) {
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
