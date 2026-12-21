/*
 * ------------------------------------------------------------------------
 * 名称：yuxing.cpp
 * 说明：主机型号 yuxing（裕兴学习机）的装配、电源、运行、输入与调试接口。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：CPU 总线：$0000-$1FFF 内部 RAM（2K 镜像）、$2000-$3FFF PPU、$4000-$4013 与 $4015 APU、
 *       $4014 精灵 DMA、$4016-$4017 手柄、鼠标与磁带（写 $4017 转给 APU 的帧计数器）、
 *       $4020-$FFFF 主板（存储与整机寄存器，见 yuxing-board.hpp）；$4018-$401F 无设备（开放总线）；
 *       PPU 总线：$0000-$3EFF 由主板译码（字符 RAM 与名称表显存），调色板在 PPU 内。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/yuxing/yuxing.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <variant>

#include "bootstrap/hardware/peripheral-timing.hpp"
#include "bootstrap/hardware/media-identity.hpp"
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
/** 鼠标的数据位：读 $4016、$4017 的位 0。 */
constexpr std::uint8_t MOUSE_DATA_BIT = 0x01;

/** 调色板的存储下标：$3F10、$3F14、$3F18、$3F1C 镜像 $3F00、$3F04、$3F08、$3F0C。 */
std::size_t paletteSlot(std::uint32_t address) {
  std::size_t index = address & 0x1FU;
  if ((index & 0x13U) == 0x10U) index &= ~std::size_t{0x10U};
  return index;
}

}  /* namespace */

/* ---------------------------------------------------------------- 鼠标的信号线 */

void YuxingMachine::MouseLines::write(std::uint16_t address, std::uint8_t value) {
  if (address == hardware::PORT_4016_ADDRESS) mouse_.write(value);
}

hw::BusRead YuxingMachine::MouseLines::read(std::uint16_t /*address*/) {
  return hw::driveBus(mouse_.read(), MOUSE_DATA_BIT);
}

/* ---------------------------------------------------------------- 装配 */

YuxingMachine::YuxingMachine(std::vector<std::uint8_t> rom, std::shared_ptr<logic::hardware::TapeDeck> tapeDeck, hw::FloppyActivity* floppyActivity,
                             std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive, hw::PrinterOutput* printerOutput,
                             contracts::hardware::PhoneLine* phoneLine)
    : cartridgeIrq_(irq_),
      ram_(INTERNAL_RAM_SIZE),
      ramDevice_(ram_),
      apu_(cpuBus_, scheduler_, irq_, rdy_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}, MASTER_CLOCK_HZ / static_cast<double>(CPU_TICKS_PER_CYCLE), false),
      /* 精灵取色是否后移由主板决定；回调只在渲染时调用，那时主板已经建好。 */
      ppu_(scheduler_, ppuBus_, nmi_, hw::ClockDomain{PPU_TICKS_PER_DOT}, 0,
           [this] {
             logic::hardware::Ppu2c02::Options options{SCANLINES_PER_FRAME, false, VBLANK_LINE};
             options.spritePaletteShifted = [this] { return board_.spritePaletteShifted(); };
             options.dropVramWriteWhileRendering = true;
             return options;
           }()),
      dma_(cpuBus_, scheduler_, rdy_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}),
      tapeDeck_(tapeDeck != nullptr ? std::move(tapeDeck) : std::make_shared<logic::hardware::TapeDeck>()),
      printer_(printerOutput != nullptr ? std::make_unique<logic::hardware::PrinterEscp>(scheduler_, *printerOutput, hardware::printerTimeoutTicks(MASTER_CLOCK_HZ)) : nullptr),
      printerPort_(printer_.get()),
      padApuPort_(pad_, apu_),
      mouseLines_(mouse_),
      tapePort_(*tapeDeck_, false),
      inputPort_(padApuPort_),
      modemPort_(inputPort_, mouseLines_, scheduler_, cartridgeIrq_, CPU_TICKS_PER_CYCLE),
      floppy_(floppyDrive != nullptr ? std::move(floppyDrive) : std::make_shared<logic::hardware::StandardFloppyDrive>()),
      fdc_(scheduler_, ignoredInterrupts_, MASTER_CLOCK_HZ, *floppy_),
      speech_(scheduler_, MASTER_CLOCK_HZ, logic::hardware::SpeechLpc::Variant::Yuxing),
      mmc3_(irq_),
      board_(std::move(rom), fdc_.controller(), speech_.chip(), keyboard_, mmc3_),
      cpu_(cpuBus_, scheduler_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}, irq_, nmi_, rdy_),
      debug_(cpuBus_, cpu_) {
  debug_.setVideoPosition([this] { return ppu_.positionAt(scheduler_.now()); });
  cpuBus_.mount(0x0000, 0x1FFF, ramDevice_);
  cpuBus_.mount(0x2000, 0x3FFF, ppu_);
  cpuBus_.mount(0x4000, 0x4013, apu_);
  cpuBus_.mount(0x4014, 0x4014, dma_);
  cpuBus_.mount(0x4015, 0x4015, apu_);
  debug_.setAudioDebug(&apu_);
  /* 鼠标与手柄同在位 0，磁带与打印机就绪同在 $4016 的位 1，都按线或合并。 */
  inputPort_.setLayers({&tapePort_, &printerPort_});
  cpuBus_.mount(0x4016, 0x4017, modemPort_);
  cpuBus_.mount(0x4020, 0xFFFF, board_.cpuSide());

  ppuBus_.mount(0x0000, 0x3EFF, board_.videoSide());

  for (unsigned index = 0; index < joypads_.size(); ++index) pad_.port(index).plug(&joypads_[index]);
  floppy_->attach(this, floppyActivity == nullptr ? std::function<void(bool)>() : [floppyActivity](bool on) { floppyActivity->motorChanged(0, on); });
}

YuxingMachine::~YuxingMachine() {
  /* 软驱与磁带机在主机之外继续存在：只解除自己的接入，盘片与磁带留在里面。 */
  floppy_->detach(this);
  try {
    tapeDeck_->unbind(scheduler_);
  } catch (...) {
    /* 析构时无法再报告，录音文件保留已写入的部分。 */
  }
}

void YuxingMachine::powerOn() {
  /* 磁带机先从旧时钟上解除（先停止，录音在这里写完）。 */
  tapeDeck_->unbind(scheduler_);
  /* 时钟先归零并丢弃旧事件，各设备复位时再登记自己的事件；CPU 最后复位，复位序列会推进时钟。 */
  modemPort_.reset();
  scheduler_.reset();
  /* 磁带机在时钟归零之后再接上，它的时间基准才随时钟一起归零。 */
  tapeDeck_->bind(scheduler_, MASTER_CLOCK_HZ);
  tapeDeck_->setAudioRate(logic::hardware::Apu2a03::SAMPLE_RATE);
  ram_.fill(0);
  keyboard_.reset();
  keyboard_.releaseAll();
  mouse_.reset();
  mouseMotion_.reset();
  fdc_.reset(true);
  speech_.reset(true);
  apu_.reset(true);
  dma_.reset(true);
  ppu_.reset(true);
  cartridgeIrq_.set(false);
  board_.reset(true);
  printerPort_.reset();
  if (printer_ != nullptr) printer_->reset();
  poweredOn_ = true;
  debug_.clearStopState();
  cpu_.reset(true);
  debug_.discardPendingHit();
}

void YuxingMachine::powerOff() {
  modemPort_.enable(false);
  poweredOn_ = false;
  /* 断电时磁带机停止并断开，磁带留在里面。 */
  tapeDeck_->unbind(scheduler_);
}

void YuxingMachine::softReset() {
  if (!poweredOn_) return;
  modemPort_.enable(false);
  keyboard_.reset();
  mouse_.reset();
  fdc_.reset(false);
  speech_.reset(false);
  apu_.reset(false);
  dma_.reset(false);
  ppu_.reset(false);
  board_.reset(false);
  printerPort_.reset();
  if (printer_ != nullptr) printer_->reset();
  cpu_.reset(false);
  debug_.clearStopState();
}

void YuxingMachine::run(hw::MasterTime ticks) {
  if (!poweredOn_ || ticks <= 0) return;
  const hw::MasterTime cycles = (ticks + CPU_TICKS_PER_CYCLE - 1) / CPU_TICKS_PER_CYCLE;
  cpu_.run(static_cast<std::uint32_t>(cycles));
  ppu_.catchUp(scheduler_.now());
  apu_.catchUp(scheduler_.now());
}

void YuxingMachine::runFrame() {
  if (!poweredOn_) return;
  /* 鼠标的位移与按键每帧开始时锁存一次。 */
  mouse_.syncFrame();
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

void YuxingMachine::takeAudio(std::vector<float>& samples) {
  if (poweredOn_) apu_.catchUp(scheduler_.now());
  apu_.takeAudio(samples);
  tapeDeck_->mixAudio(samples);
  speech_.mixInto(samples);
}

void YuxingMachine::setButtons(unsigned port, std::uint8_t buttons) {
  if (port >= joypads_.size()) throw shared::CoreError(hw::ERROR_PORT_NOT_FOUND, "手柄口只有 2 个，编号为 0 与 1");
  joypads_[port].setButtons(buttons);
}

/* ---------------------------------------------------------------- 输入 */

void YuxingMachine::input(const hw::InputEvent& event) {
  if (const auto* key = std::get_if<hw::KeyInput>(&event)) {
    /* 键位表里没有的键丢弃。 */
    keyboard_.setKey(key->code, key->down);
  } else if (const auto* mouse = std::get_if<hw::MouseInput>(&event)) {
    applyMouse(*mouse);
  }
}

void YuxingMachine::applyMouse(const hw::MouseInput& mouse) {
  mouse_.setPacketMotion(mouse.packetMotion);
  /* 【Web 移植补丁】两条路按 MouseInput::hasPointer 分流：
     · 未捕获 Pointer Lock 时，Web 端置 hasPointer=true 并送画面坐标（mouse.x / mouse.y）——
       这时交给 setPointer，由 MouseYuxing 自己算向目标逼近的位移，
       快速甩动不会因单帧位移超限丢步；
     · 已捕获（Pointer Lock 生效）时，Web 端置 hasPointer=false，只给 dx/dy ——
       走上游原本的 move()，语义与桌面版完全一致（桌面版从不设 hasPointer）。

     为什么用显式标志、不看 x/y 的数值：
     **数值分不开两条路**。上游 MouseInput 的 x/y 默认就是 0，桌面版与全部上游测试
     都只填 dx/dy、不碰 x/y；而画面左上角 (0, 0) 又是完全合法的坐标。
     用 "x >= 0" 当判据会把每一个上游事件都判成绝对坐标，
     位移被吞掉 —— 上游 yuxing-machine-test 的
     MouseEventsFeedThePacketOfTheNextFrame 正是这样挂的（报 $60，丢位移）。

     也不能用「本步位移是否为 0」判断：MouseMotion::take() 会把小数位移攒够
     1 个单位才吐出，吐出时 dx/dy 基本都不为 0，用它当判据等于只剩位移一条路，
     未捕获状态下画面里的鼠标就一动不动。
     另外 x = -1 是前端约定的「无坐标」哨兵值，前端捕获态仍送它，
     核心侧不看它了，但保留这个值不影响判断。 */
  if (mouse.kind == hw::MouseKind::Move && mouse.hasPointer) {
    /* 裕兴鼠标只有左右键。 */
    std::uint8_t pointerButtons = 0;
    if ((mouse.buttons & 0x01U) != 0) pointerButtons = static_cast<std::uint8_t>(pointerButtons | logic::hardware::MouseYuxing::BUTTON_LEFT);
    if ((mouse.buttons & 0x02U) != 0) pointerButtons = static_cast<std::uint8_t>(pointerButtons | logic::hardware::MouseYuxing::BUTTON_RIGHT);
    mouse_.setPointer(static_cast<int>(std::lround(mouse.x)), static_cast<int>(std::lround(mouse.y)), pointerButtons);
    return;
  }
  mouse_.releasePointer();

  const std::optional<hardware::MouseStep> step = mouseMotion_.take(mouse);
  if (!step) return;
  /* 裕兴鼠标只有左右键。 */
  std::uint8_t buttons = 0;
  if (step->left) buttons = static_cast<std::uint8_t>(buttons | logic::hardware::MouseYuxing::BUTTON_LEFT);
  if (step->right) buttons = static_cast<std::uint8_t>(buttons | logic::hardware::MouseYuxing::BUTTON_RIGHT);
  mouse_.move(step->dx, step->dy, buttons);
}

/* ---------------------------------------------------------------- 存档与读档 */

namespace {

/** 存档里主机型号的名字。 */
constexpr std::string_view YUXING_STATE_MACHINE = "yuxing";

}  /* namespace */

/**
 * 存档的写入顺序与读档的读取顺序必须一致：先是主机的型号、时钟与盘片身份，
 * 再是软驱的机械状态、信号线、总线、各片与部件，最后是 CPU；
 * 盘片与磁带的内容不在存档里，存的是它们的身份（盘片的大小与来源、
 * 磁带的文件与位置），读档时不是同一份就从原来的文件放回去；
 * 打印机进行中的页也不存。
 */
std::vector<std::uint8_t> YuxingMachine::saveState() const {
  if (modemPort_.enabled()) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "请先关闭 Modem 再存档");
  if (!poweredOn_) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "主机没有通电，不能存档");
  hw::StateWriter out;
  out.section(hw::stateTag("YUXM"));
  out.text(std::string(YUXING_STATE_MACHINE));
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
  mouse_.saveState(out);
  tapePort_.saveState(out);
  fdc_.controller().saveState(out);
  speech_.saveState(out);
  mmc3_.saveState(out);
  board_.saveState(out);
  cpu_.saveState(out);
  return out.take();
}

void YuxingMachine::loadState(std::span<const std::uint8_t> state) {
  if (modemPort_.enabled()) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "请先关闭 Modem 再读档");
  hw::StateReader in(state);
  in.section(hw::stateTag("YUXM"));
  if (in.text() != YUXING_STATE_MACHINE) throw hw::StateReader::corrupt("存档不是裕兴学习机的存档");
  const hw::MasterTime now = in.i64();
  const hw::EventId nextEventId = in.u64();
  /* 盘片身份的检查在改动任何状态之前。 */
  checkFloppyIdentity(in, *floppy_, "软驱");
  /* 进行中的页不存：时钟恢复前先让打印机复位，它此时还能取消自己登记的超时事件。 */
  if (printer_ != nullptr) printer_->reset();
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
  mouse_.loadState(in);
  tapePort_.loadState(in);
  fdc_.controller().loadState(in);
  speech_.loadState(in);
  mmc3_.loadState(in);
  board_.loadState(in);
  cpu_.loadState(in);
  in.finish();
  mouseMotion_.reset();
  tapeDeck_->bind(scheduler_, MASTER_CLOCK_HZ);
  tapeDeck_->setAudioRate(logic::hardware::Apu2a03::SAMPLE_RATE);
  applyTapeIdentity(tape, *tapeDeck_);
  poweredOn_ = true;
  debug_.clearStopState();
  debug_.discardPendingHit();
}

/* ---------------------------------------------------------------- 调试接口 */

std::vector<hw::MemorySpace> YuxingMachine::memorySpaces() const {
  return {
      {"cpu", "CPU 总线 $0000-$FFFF：读不产生副作用，寄存器类地址读出 0；写经真实的总线，与 CPU 写一样有副作用", CPU_SPACE_SIZE, true},
      {"ppu", "PPU 总线 $0000-$3FFF：图案区是字符 RAM，$2000 起是名称表显存，$3F00 起是调色板；读不产生副作用", PPU_SPACE_SIZE, true},
      {"board.ram", "内部 RAM（2K，$0000-$1FFF 每 2K 镜像一次）", INTERNAL_RAM_SIZE, true},
      {"board.rom", "ROM（1024K，只读，不含 iNES 文件头）", YuxingBoard::ROM_SIZE, false},
      {"board.programRam", "程序 RAM（1024K，$6000 起与 $8000 起的窗口按页接到这里）", YuxingBoard::PROGRAM_RAM_SIZE, true},
      {"board.mmc3WorkRam", "MMC3 工作 RAM（8K，MMC3 模式且 reg5500 位 2 为 1 时接到 $6000 窗口）", YuxingBoard::MMC3_WORK_RAM_SIZE, true},
      {"board.staticRam", "静态 RAM（32K，小容量型号的 reg5500 位 0-1 为 1-3 时接到 $6000 窗口）", YuxingBoard::STATIC_RAM_SIZE, true},
      {"board.characterRam", "字符 RAM（128K，按页接到图案区）", YuxingBoard::CHARACTER_RAM_SIZE, true},
      {"board.nametable", "名称表显存（2K）", YuxingBoard::NAMETABLE_SIZE, true},
      {"chip.oam", "PPU 的精灵属性存储（OAM）", OAM_SIZE, true},
      {"chip.palette", "PPU 的调色板（32 字节，$3F10、$3F14、$3F18、$3F1C 是 $3F00、$3F04、$3F08、$3F0C 的镜像，这里是未镜像的存储）", PALETTE_SIZE, true},
  };
}

void YuxingMachine::readMemory(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) {
  const auto copyFrom = [&](const std::vector<std::uint8_t>& bytes) {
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
  } else if (space == "board.programRam") {
    copyFrom(board_.programRam());
  } else if (space == "board.mmc3WorkRam") {
    copyFrom(board_.mmc3WorkRam());
  } else if (space == "board.staticRam") {
    copyFrom(board_.staticRam());
  } else if (space == "board.characterRam") {
    copyFrom(board_.characterRam());
  } else if (space == "board.nametable") {
    checkRange(space, YuxingBoard::NAMETABLE_SIZE, address, out.size());
    std::copy_n(board_.nametable().begin() + address, out.size(), out.begin());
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

void YuxingMachine::writeMemory(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) {
  /* 调试写入不触发读写断点，也不进记录。 */
  const CpuDebugKit::Suspend suspend(debug_, true);
  const auto copyTo = [&](std::vector<std::uint8_t>& target) {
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
  } else if (space == "board.rom") {
    throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 board.rom 是只读的");
  } else if (space == "board.programRam") {
    copyTo(board_.programRam());
  } else if (space == "board.mmc3WorkRam") {
    copyTo(board_.mmc3WorkRam());
  } else if (space == "board.staticRam") {
    copyTo(board_.staticRam());
  } else if (space == "board.characterRam") {
    copyTo(board_.characterRam());
  } else if (space == "board.nametable") {
    checkRange(space, YuxingBoard::NAMETABLE_SIZE, address, bytes.size());
    std::copy(bytes.begin(), bytes.end(), board_.nametable().begin() + address);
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

hw::AddressTarget YuxingMachine::resolve(std::string_view space, std::uint32_t address) const {
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, 1);
    if (address < 0x2000U) return {"ram", "board.ram", address & (INTERNAL_RAM_SIZE - 1), "内部 RAM，$0000-$1FFF 每 2K 镜像一次"};
    if (address < 0x4000U) return {"register", "chip.ppu", address & 7U, "PPU 寄存器，$2000-$3FFF 每 8 字节镜像一次"};
    if (address == 0x4014U) return {"register", "chip.dma", 0, "精灵 DMA"};
    if (address <= 0x4013U || address == 0x4015U) return {"register", "chip.apu", address - 0x4000U, "APU 寄存器"};
    if (address <= 0x4017U) return {"register", "chip.input", address - 0x4016U, "手柄 1 与 2、鼠标、磁带与打印机（写 $4017 同时属于 APU 的帧计数器）"};
    if (address < 0x4020U) return {"none", "", 0, "没有设备，读到总线上最近的值"};
    const YuxingBoard::CpuLocation where = board_.locate(static_cast<std::uint16_t>(address));
    switch (where.kind) {
      case YuxingBoard::CpuLocation::Kind::Register:
        return {"register", "board.registers", where.offset, "整机寄存器（软驱、键盘、语音、页寄存器）"};
      case YuxingBoard::CpuLocation::Kind::Rom:
        return {"rom", "board.rom", where.offset, "ROM"};
      case YuxingBoard::CpuLocation::Kind::ProgramRam:
        return {"ram", "board.programRam", where.offset, "程序 RAM"};
      case YuxingBoard::CpuLocation::Kind::Mmc3WorkRam:
        return {"ram", "board.mmc3WorkRam", where.offset, "MMC3 工作 RAM"};
      case YuxingBoard::CpuLocation::Kind::StaticRam:
        return {"ram", "board.staticRam", where.offset, "静态 RAM"};
      case YuxingBoard::CpuLocation::Kind::None:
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

std::vector<std::string> YuxingMachine::stateModules() const { return {"cpu", "ppu", "board"}; }

std::vector<hw::StateField> YuxingMachine::readState(std::string_view module) const {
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
    const YuxingBoard::Registers registers = board_.registers();
    return {field("reg4800", registers.reg4800, "$4800：位 0-4 ROM 页，位 5 页寄存器模式，位 7 分屏"),
            field("reg5500", registers.reg5500, "$5500：位 0-1 $6000 窗口，位 2 程序 RAM 模式，位 3 水平镜像，位 6 32K 页，位 7 4 分屏"),
            field("reg5501", registers.reg5501, "$5501：位 0-3 字符页，位 7 MMC3 模式"),
            field("pageRegister", registers.pageRegister, "程序 RAM 的页寄存器（$8000 起写入）"),
            field("keyboardRows", registers.keyboardRows, "键盘的行选择（$4202、$4203）"),
            field("mmc3Mode", registers.mmc3Mode ? 1 : 0, "是否在 MMC3 模式"),
            field("horizontalMirroring", registers.horizontalMirroring ? 1 : 0, "名称表水平镜像"),
            field("textMode", registers.textMode ? 1 : 0, "汉字单色模式"),
            field("fourWaySplit", registers.fourWaySplit ? 1 : 0, "4 分屏")};
  }
  throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
}

void YuxingMachine::writeState(std::string_view module, std::span<const hw::StateField> fields) {
  if (module == "ppu" || module == "board") throw shared::CoreError(hw::ERROR_INVALID_STATE, std::string(module) + " 的状态只读");
  if (module != "cpu") throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
  debug_.writeCpuState(fields);
}

hw::StepResult YuxingMachine::step(hw::StepUnit unit, std::uint64_t count, bool stopAtBreakpoints) {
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
