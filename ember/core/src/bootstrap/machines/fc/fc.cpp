/*
 * ------------------------------------------------------------------------
 * 名称：fc.cpp
 * 说明：主机型号 fc（经典 FC）的装配、电源与运行，以及卡带声明的制式与设备。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：CPU 总线：$0000-$1FFF 内部 RAM（2K 镜像）、
 *       $2000-$3FFF PPU（每 8 字节镜像）、$4000-$4013 与 $4015 APU、
 *       $4014 精灵 DMA、$4016-$4017 手柄口（写 $4017 同时转给 APU 的帧计数器）、
 *       $4020-$FFFF 卡槽；$4018-$401F 无设备（开放总线）；
 *       PPU 总线：$0000-$1FFF 图案表（卡槽）、
 *       $2000-$3EFF 名称表（按显存控制线选择主板显存或卡带），调色板在 PPU 内。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/fc/fc.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <variant>

#include "bootstrap/hardware/peripheral-timing.hpp"
#include "bootstrap/hardware/media-identity.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap {

namespace hw = contracts::hardware;

namespace {

/** 内部 RAM 的容量（字节）。 */
constexpr std::size_t INTERNAL_RAM_SIZE = 2048;

}  /* namespace */

const FcMachine::Timing& FcMachine::timingFor(hw::Region region) {
  switch (region) {
    case hw::Region::Pal:
      return PAL_TIMING;
    case hw::Region::Dendy:
      return DENDY_TIMING;
    case hw::Region::Ntsc:
      break;
  }
  return NTSC_TIMING;
}

FcMachine::FcMachine(std::shared_ptr<logic::hardware::TapeDeck> tapeDeck, std::shared_ptr<const hw::HardwareCatalog> devices, std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive,
                     hw::FloppyActivity* floppyActivity, hw::PrinterOutput* printerOutput, hw::Region region)
    : region_(region),
      timing_(timingFor(region)),
      cartridgeIrq_(irq_),
      ram_(INTERNAL_RAM_SIZE),
      ramDevice_(ram_),
      nametableRam_(slot_),
      apu_(cpuBus_, scheduler_, irq_, rdy_, hw::ClockDomain{timing_.cpuTicksPerCycle}, timing_.masterClockHz / static_cast<double>(timing_.cpuTicksPerCycle), region == hw::Region::Pal),
      ppu_(scheduler_, ppuBus_, nmi_, hw::ClockDomain{timing_.ppuTicksPerDot}, PPU_PHASE_TICKS, logic::hardware::Ppu2c02::Options{timing_.frameLines, timing_.oddFrameSkip, timing_.vblankLine}),
      dma_(cpuBus_, scheduler_, rdy_, hw::ClockDomain{timing_.cpuTicksPerCycle}),
      tapeDeck_(tapeDeck != nullptr ? std::move(tapeDeck) : std::make_shared<logic::hardware::TapeDeck>()),
      padApuPort_(pad_, apu_),
      tapePort_(*tapeDeck_, true),
      familyKeyboardLines_(keyboard_),
      inputPort_(padApuPort_),
      cpu_(cpuBus_, scheduler_, hw::ClockDomain{timing_.cpuTicksPerCycle}, irq_, nmi_, rdy_),
      debug_(cpuBus_, cpu_),
      floppyBay_(floppyDrive != nullptr ? std::make_unique<StandardFloppyBay>(std::move(floppyDrive), floppyActivity) : nullptr),
      deviceCatalog_(std::move(devices)),
      printerOutput_(printerOutput) {
  debug_.setVideoPosition([this] { return ppu_.positionAt(scheduler_.now()); });
  cpuBus_.mount(0x0000, 0x1FFF, ramDevice_);
  cpuBus_.mount(0x2000, 0x3FFF, ppu_);
  cpuBus_.mount(0x4000, 0x4013, apu_);
  cpuBus_.mount(0x4014, 0x4014, dma_);
  cpuBus_.mount(0x4015, 0x4015, apu_);
  debug_.setAudioDebug(&apu_);
  connectInputLayers();
  cpuBus_.mount(0x4016, 0x4017, inputPort_);
  cpuBus_.mount(0x4020, 0xFFFF, slot_.cpuSide());

  ppuBus_.mount(0x0000, 0x1FFF, slot_.ppuSide());
  ppuBus_.mount(0x2000, 0x3EFF, nametableRam_);

  for (unsigned index = 0; index < joypads_.size(); ++index) pad_.port(index).plug(&joypads_[index]);
}

void FcMachine::setDendyFrameLines(int lines) {
  frameLines_ = lines;
  ppu_.setTiming(frameLines_, frameLines_ - DENDY_VBLANK_LINES_BEFORE_END, false);
}

FcMachine::~FcMachine() {
  /* 磁带机在主机之外继续存在：只解除绑定的是自己的调度器，不影响已经接上新主机的磁带机。 */
  try {
    tapeDeck_->unbind(scheduler_);
  } catch (...) {
    /* 析构时无法再报告，录音文件保留已写入的部分。 */
  }
}

void FcMachine::powerOn() {
  /* 磁带机先从旧时钟上解除（先停止，录音在这里写完）。 */
  tapeDeck_->unbind(scheduler_);
  keyboard_.reset();
  /* 时钟先归零并丢弃旧事件，各设备复位时再登记自己的事件；CPU 最后复位，复位序列会推进时钟。 */
  scheduler_.reset();
  /* 磁带机在时钟归零之后再接上，它的时间基准才随时钟一起归零。 */
  tapeDeck_->bind(scheduler_, masterClockHz_);
  tapeDeck_->setAudioRate(logic::hardware::Apu2a03::SAMPLE_RATE);
  for (auto& device : portDevices_) {
    device->reset(true);
    device->releaseAll();
  }
  for (auto& device : busDevices_) {
    device->reset(true);
    device->releaseAll();
  }
  if (printer_ != nullptr) printer_->reset();
  ram_.fill(0);
  nametableRam_.fill(0);
  apu_.reset(true);
  dma_.reset(true);
  ppu_.reset(true);
  cartridgeIrq_.set(false);
  slot_.reset(true);
  poweredOn_ = true;
  debug_.clearStopState();
  cpu_.reset(true);
  debug_.discardPendingHit();
}

void FcMachine::powerOff() {
  poweredOn_ = false;
  /* 断电时磁带机停止并断开，磁带留在里面。 */
  tapeDeck_->unbind(scheduler_);
}

void FcMachine::softReset() {
  if (!poweredOn_) return;
  keyboard_.reset();
  for (auto& device : portDevices_) {
    device->reset(false);
    device->releaseAll();
  }
  for (auto& device : busDevices_) {
    device->reset(false);
    device->releaseAll();
  }
  apu_.reset(false);
  dma_.reset(false);
  ppu_.reset(false);
  slot_.reset(false);
  cpu_.reset(false);
  debug_.clearStopState();
}

void FcMachine::run(hw::MasterTime ticks) {
  if (!poweredOn_ || ticks <= 0) return;
  const hw::MasterTime cycles = (ticks + timing_.cpuTicksPerCycle - 1) / timing_.cpuTicksPerCycle;
  cpu_.run(static_cast<std::uint32_t>(cycles));
  ppu_.catchUp(scheduler_.now());
  apu_.catchUp(scheduler_.now());
}

void FcMachine::runFrame() {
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

void FcMachine::takeAudio(std::vector<float>& samples) {
  if (poweredOn_) apu_.catchUp(scheduler_.now());
  apu_.takeAudio(samples);
  tapeDeck_->mixAudio(samples);
  for (auto& device : busDevices_) device->mixAudio(samples);
}

/** 接上或拔下键盘时键盘的按键与行列计数器都复位。 */
void FcMachine::connectFamilyKeyboard(bool connected) {
  keyboard_.releaseAll();
  keyboard_.reset();
  familyKeyboardConnected_ = connected;
  connectInputLayers();
}

/** 磁带与键盘接在单独的信号线上；卡带声明的设备接在最后，是否占用手柄插座由设备自己给出。 */
void FcMachine::connectInputLayers() {
  std::vector<hw::InputPortDevice*> layers{&tapePort_};
  if (familyKeyboardConnected_) layers.push_back(&familyKeyboardLines_);
  for (const auto& device : portDevices_) layers.push_back(device.get());
  inputPort_.setLayers(std::move(layers));
}

/** 键盘与鼠标事件先给卡带声明的设备，再给 Family BASIC 键盘，剩下的交给卡带的脚本。 */
void FcMachine::input(const hw::InputEvent& event) {
  /* 声明了键盘时键盘事件只给设备（键位表里没有的键丢弃）；鼠标事件被设备收下时就不交给脚本。 */
  if (const auto* key = std::get_if<hw::KeyInput>(&event)) {
    if (declaredKeyboard_) {
      for (auto& device : portDevices_) device->setKey(key->code, key->down);
      for (auto& device : busDevices_) device->setKey(key->code, key->down);
      return;
    }
  } else if (const auto* mouse = std::get_if<hw::MouseInput>(&event)) {
    bool taken = false;
    for (auto& device : portDevices_) taken = device->mouse(*mouse) || taken;
    for (auto& device : busDevices_) taken = device->mouse(*mouse) || taken;
    if (taken) return;
  }
  /* 接上 Family BASIC 键盘后，键盘事件只给键盘（键位表里没有的键丢弃）。 */
  if (familyKeyboardConnected_) {
    if (const auto* key = std::get_if<hw::KeyInput>(&event)) {
      keyboard_.setKey(key->code, key->down);
      return;
    }
  }
  slot_.input(event);
}

void FcMachine::setButtons(unsigned port, std::uint8_t buttons) {
  if (port >= joypads_.size()) throw shared::CoreError(hw::ERROR_PORT_NOT_FOUND, "手柄口只有 2 个，编号为 0 与 1");
  joypads_[port].setButtons(buttons);
}

/**
 * 应用卡带声明的硬件：先改制式，再按声明创建设备（设备要用到打印机时先创建打印机），
 * 输入口设备接到 $4016-$4017，卡带地址范围内的设备由卡带按标识取用。
 */
void FcMachine::applyCartridgeHardware(const hw::CartridgeHardware& hardware) {
  /* 制式：分频与 APU 的周期表在构造时定下，
     卡带声明的制式与主机不一致时报错（NTSC 是默认值，不算声明） */
  if (hardware.region != hw::Region::Ntsc && hardware.region != region_) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "主机没有按卡带声明的制式创建，不能应用它的时序");
  if (hardware.region == hw::Region::Dendy && hardware.frameLines != 0) setDendyFrameLines(hardware.frameLines);
  if (hardware.ports.empty() && hardware.bus.empty()) return;
  if (deviceCatalog_ == nullptr) throw shared::CoreError(hw::ERROR_DEVICE_UNKNOWN, "这台主机没有设备目录，不能创建卡带声明的设备");

  /* 设备的特性：键盘、鼠标、打印机 */
  bool needsPrinter = false;
  const auto noteTraits = [&](hw::DeviceRole role, const hw::HardwareDevice& spec) {
    const hw::DeviceTraits traits = deviceCatalog_->traits(role, spec.type);
    declaredKeyboard_ = declaredKeyboard_ || traits.keyboard;
    declaredMouse_ = declaredMouse_ || traits.mouse;
    needsPrinter = needsPrinter || traits.printer;
  };
  for (const hw::HardwareDevice& spec : hardware.ports) noteTraits(hw::DeviceRole::Port, spec);
  for (const hw::HardwareDevice& spec : hardware.bus) noteTraits(hw::DeviceRole::Bus, spec);

  /* 打印机：只在声明了用到打印机的设备、又有打印输出方时创建 */
  if (needsPrinter && printerOutput_ != nullptr && printer_ == nullptr) {
    printer_ = std::make_unique<logic::hardware::PrinterEscp>(scheduler_, *printerOutput_, hardware::printerTimeoutTicks(masterClockHz_));
  }
  hw::ParallelPort& parallel = printer_ != nullptr ? static_cast<hw::ParallelPort&>(*printer_) : noPrinter_;
  const hw::DeviceEnvironment environment{scheduler_, masterClockHz_, framesPerSecond(), hw::ClockDomain{timing_.cpuTicksPerCycle}, floppyBay_.get(), parallel};

  /* 输入口设备与卡带地址范围内的设备 */
  for (const hw::HardwareDevice& spec : hardware.ports) {
    std::unique_ptr<hw::PortDevice> device = deviceCatalog_->createPort(spec, environment);
    deviceIds_.emplace_back(spec.id, device.get());
    portDevices_.push_back(std::move(device));
  }
  connectInputLayers();
  for (const hw::HardwareDevice& spec : hardware.bus) {
    std::unique_ptr<hw::CartridgeDevice> device = deviceCatalog_->createBus(spec, environment);
    deviceIds_.emplace_back(spec.id, device.get());
    busDevices_.push_back(std::move(device));
  }
}

hw::PrinterControl* FcMachine::printer() { return printer_.get(); }

hw::CartridgeDevice* FcMachine::cartridgeDevice(std::string_view id) {
  const auto found = std::find_if(deviceIds_.begin(), deviceIds_.end(), [&](const auto& item) { return item.first == id; });
  return found == deviceIds_.end() ? nullptr : found->second;
}

/* ---------------------------------------------------------------- 存档与读档 */

namespace {

/** 存档里主机型号的名字。 */
constexpr std::string_view FC_STATE_MACHINE = "fc";

}  /* namespace */

/**
 * 存档的写入顺序与读档的读取顺序必须一致：先是主机的制式与时钟，再是信号线、总线、各片存储与芯片、卡带，最后是 CPU；
 * 每个部件以自己的段标记开头，顺序错位时读档立即报错。
 */
std::vector<std::uint8_t> FcMachine::saveState() const {
  if (!poweredOn_) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "主机没有通电，不能存档");
  hw::StateWriter out;
  out.section(hw::stateTag("FCMC"));
  out.text(std::string(FC_STATE_MACHINE));
  out.f64(masterClockHz_);
  out.i32(frameLines_);
  out.boolean(oddFrameSkip_);
  out.boolean(familyKeyboardConnected_);
  out.u32(static_cast<std::uint32_t>(portDevices_.size()));
  out.u32(static_cast<std::uint32_t>(busDevices_.size()));
  out.i64(scheduler_.now());
  out.u64(scheduler_.nextEventId());
  saveTapeIdentity(out, *tapeDeck_);
  irq_.saveState(out);
  nmi_.saveState(out);
  rdy_.saveState(out);
  cpuBus_.saveState(out);
  ppuBus_.saveState(out);
  ram_.saveState(out);
  nametableRam_.saveState(out);
  apu_.saveState(out);
  ppu_.saveState(out);
  dma_.saveState(out);
  for (const logic::hardware::Joypad& joypad : joypads_) joypad.saveState(out);
  keyboard_.saveState(out);
  tapePort_.saveState(out);
  for (const auto& device : portDevices_) device->saveState(out);
  for (const auto& device : busDevices_) device->saveState(out);
  slot_.saveState(out);
  cpu_.saveState(out);
  return out.take();
}

void FcMachine::loadState(std::span<const std::uint8_t> state) {
  hw::StateReader in(state);
  in.section(hw::stateTag("FCMC"));
  if (in.text() != FC_STATE_MACHINE) throw hw::StateReader::corrupt("存档不是经典 FC 的存档");
  /* 制式与键盘接入由装配决定，必须与存档时一致；这些检查在改动任何状态之前。 */
  if (in.f64() != masterClockHz_ || in.i32() != frameLines_ || in.boolean() != oddFrameSkip_) throw hw::StateReader::corrupt("主机的制式与存档不同");
  if (in.boolean() != familyKeyboardConnected_) throw hw::StateReader::corrupt("Family BASIC 键盘的接入状态与存档不同");
  if (in.u32() != portDevices_.size() || in.u32() != busDevices_.size()) throw hw::StateReader::corrupt("卡带声明的设备与存档不同");
  const hw::MasterTime now = in.i64();
  const hw::EventId nextEventId = in.u64();
  /* 进行中的页不存：时钟恢复前先让打印机复位，它此时还能取消自己登记的超时事件。 */
  if (printer_ != nullptr) printer_->reset();
  /* 磁带机先从旧时钟上解除，时钟恢复后再按新时间接上（停止状态，磁带留在里面）。 */
  tapeDeck_->unbind(scheduler_);
  const TapeIdentity tape = loadTapeIdentity(in, *tapeDeck_);
  scheduler_.restoreClock(now, nextEventId);
  irq_.loadState(in);
  nmi_.loadState(in);
  rdy_.loadState(in);
  cpuBus_.loadState(in);
  ppuBus_.loadState(in);
  ram_.loadState(in);
  nametableRam_.loadState(in);
  apu_.loadState(in);
  ppu_.loadState(in);
  dma_.loadState(in);
  for (logic::hardware::Joypad& joypad : joypads_) joypad.loadState(in);
  keyboard_.loadState(in);
  tapePort_.loadState(in);
  for (const auto& device : portDevices_) device->loadState(in);
  for (const auto& device : busDevices_) device->loadState(in);
  slot_.loadState(in);
  cpu_.loadState(in);
  in.finish();
  tapeDeck_->bind(scheduler_, masterClockHz_);
  tapeDeck_->setAudioRate(logic::hardware::Apu2a03::SAMPLE_RATE);
  applyTapeIdentity(tape, *tapeDeck_);
  poweredOn_ = true;
  debug_.clearStopState();
  debug_.discardPendingHit();
}

/* ---------------------------------------------------------------- 调试接口 */

namespace {

constexpr std::size_t CPU_SPACE_SIZE = 0x10000;
constexpr std::size_t PPU_SPACE_SIZE = 0x4000;
constexpr std::size_t NAMETABLE_SIZE = 2048;
constexpr std::size_t OAM_SIZE = 256;
constexpr std::size_t PALETTE_SIZE = 32;

/** 调色板的存储下标：$3F10、$3F14、$3F18、$3F1C 镜像 $3F00、$3F04、$3F08、$3F0C。 */
std::size_t paletteSlot(std::uint32_t address) {
  std::size_t index = address & 0x1FU;
  if ((index & 0x13U) == 0x10U) index &= ~std::size_t{0x10U};
  return index;
}

using debugging::checkRange;
using debugging::field;
using debugging::unknownSpace;

}  /* namespace */

std::vector<hw::MemorySpace> FcMachine::memorySpaces() const {
  return {
      {"cpu", "CPU 总线 $0000-$FFFF：读不产生副作用，寄存器类地址读出 0；写经真实的总线，与 CPU 写一样有副作用", CPU_SPACE_SIZE, true},
      {"ppu", "PPU 总线 $0000-$3FFF：图案表与名称表经卡槽，$3F00 起是调色板；读不产生副作用", PPU_SPACE_SIZE, true},
      {"board.ram", "主板的内部 RAM（2K）", INTERNAL_RAM_SIZE, true},
      {"board.nametable", "主板的名称表显存（2K）", NAMETABLE_SIZE, true},
      {"chip.oam", "PPU 的精灵属性存储（OAM）", OAM_SIZE, true},
      {"chip.palette", "PPU 的调色板（32 字节，$3F10、$3F14、$3F18、$3F1C 是 $3F00、$3F04、$3F08、$3F0C 的镜像，这里是未镜像的存储）", PALETTE_SIZE, true},
  };
}

void FcMachine::readMemory(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) {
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
  } else if (space == "board.nametable") {
    checkRange(space, NAMETABLE_SIZE, address, out.size());
    std::copy_n(nametableRam_.bytes().begin() + address, out.size(), out.begin());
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

void FcMachine::writeMemory(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) {
  /* 调试写入不触发读写断点，也不进记录。 */
  const CpuDebugKit::Suspend suspend(debug_, true);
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
  } else if (space == "board.nametable") {
    checkRange(space, NAMETABLE_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) nametableRam_.poke(address + index, bytes[index]);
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

hw::AddressTarget FcMachine::resolve(std::string_view space, std::uint32_t address) const {
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, 1);
    if (address < 0x2000U) return {"ram", "board.ram", address & (INTERNAL_RAM_SIZE - 1), "内部 RAM，$0000-$1FFF 每 2K 镜像一次"};
    if (address < 0x4000U) return {"register", "chip.ppu", address & 7U, "PPU 寄存器，$2000-$3FFF 每 8 字节镜像一次"};
    if (address == 0x4014U) return {"register", "chip.dma", 0, "精灵 DMA"};
    if (address <= 0x4013U || address == 0x4015U) return {"register", "chip.apu", address - 0x4000U, "APU 寄存器"};
    if (address <= 0x4017U) return {"register", "chip.pad", address - 0x4016U, "手柄口（写 $4017 同时属于 APU 的帧计数器）"};
    if (address < 0x4020U) return {"none", "", 0, "没有设备，读到总线上最近的值"};
    return {"cartridge", "", address, "由卡槽里的卡带响应"};
  }
  if (space == "ppu") {
    checkRange(space, PPU_SPACE_SIZE, address, 1);
    if (address < 0x2000U) return {"cartridge", "", address, "图案表，由卡槽里的卡带响应"};
    if (address < 0x3F00U) {
      const hw::CiramControl control = slot_.ciramControl(static_cast<std::uint16_t>(address));
      if (!control.enable) return {"cartridge", "", address, "名称表，由卡带自带的显存响应"};
      return {"ram", "board.nametable", (control.a10 ? 0x400U : 0U) | (address & 0x3FFU), "名称表，由主板的显存响应（连法由卡带决定）"};
    }
    return {"ram", "chip.palette", paletteSlot(address), "调色板（每 32 字节镜像一次）"};
  }
  unknownSpace(space);
}

std::vector<std::string> FcMachine::stateModules() const { return {"cpu", "ppu"}; }

std::vector<hw::StateField> FcMachine::readState(std::string_view module) const {
  if (module == "cpu") return debug_.readCpuState();
  if (module == "ppu") {
    return {field("scanline", ppu_.scanline(), "当前扫描线（0 到 261，261 是预渲染行）"),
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
  throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
}

void FcMachine::writeState(std::string_view module, std::span<const hw::StateField> fields) {
  if (module == "ppu") throw shared::CoreError(hw::ERROR_INVALID_STATE, "ppu 的状态只读");
  if (module != "cpu") throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
  debug_.writeCpuState(fields);
}

hw::StepResult FcMachine::step(hw::StepUnit unit, std::uint64_t count, bool stopAtBreakpoints) {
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
