/*
 * ------------------------------------------------------------------------
 * 名称：apple2e.cpp
 * 说明：主机型号 apple2e（苹果 IIe）与 apple2ee（苹果 IIe 增强版）的装配、电源、运行、
 *       输入与调试接口。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：整个 CPU 地址空间由主板译码（见 apple2e-board.hpp）；没有 PPU、APU 与中断源，
 *       画面由视频生成器按帧画出，声音只有一位扬声器与磁带。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/apple2e/apple2e.hpp"

#include <algorithm>
#include <string>
#include <variant>

#include "bootstrap/machines/apple2e/apple2e-charset.hpp"
#include "bootstrap/machines/apple2e/apple2e-prom.hpp"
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

constexpr std::size_t CPU_SPACE_SIZE = 0x10000;

}  /* namespace */

/* ---------------------------------------------------------------- 装配 */

Apple2eMachine::Apple2eMachine(Apple2eVariant variant, std::vector<std::uint8_t> rom, std::shared_ptr<logic::hardware::TapeDeck> tapeDeck, hw::FloppyActivity* floppyActivity,
                               std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive, hw::PrinterOutput* printerOutput, bool withZ80Card, bool withRamCard,
                               std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDriveB)
    : cartridgeIrq_(irq_),
      floppy_(floppyDrive != nullptr ? std::move(floppyDrive) : std::make_shared<logic::hardware::StandardFloppyDrive>()),
      floppyB_(floppyDriveB != nullptr ? std::move(floppyDriveB) : std::make_shared<logic::hardware::StandardFloppyDrive>()),
      tapeDeck_(tapeDeck != nullptr ? std::move(tapeDeck) : std::make_shared<logic::hardware::TapeDeck>()),
      keyboard_(logic::hardware::Apple2KeyboardModel::AppleIIe),
      speaker_(MASTER_CLOCK_HZ, logic::hardware::Apu2a03::SAMPLE_RATE),
      printer_(printerOutput != nullptr ? std::make_unique<logic::hardware::PrinterEscp>(scheduler_, *printerOutput, hardware::printerTimeoutTicks(MASTER_CLOCK_HZ)) : nullptr),
      parallel_(printer_ != nullptr ? static_cast<hw::ParallelPort&>(*printer_) : static_cast<hw::ParallelPort&>(nullParallel_)),
      disk_(scheduler_, DISK_BIT_TICKS, DISK_MOTOR_OFF_TICKS, logic::hardware::disk2::appleFormatOf),
      board_(std::move(rom), apple2e_prom::BOOT_16, scheduler_, keyboard_, disk_, speaker_, *tapeDeck_, parallel_, CPU_TICKS_PER_CYCLE, variant.isEnhanced),
      video_(scheduler_, board_, MASTER_TICKS_PER_LINE, LINE_STRETCH_TICKS),
      cpu_(cpuBus_, scheduler_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}, irq_, nmi_, rdy_),
      debug_(cpuBus_, cpu_) {
  /* 完整的 6502 或 65C02：ADC 与 SBC 支持十进制模式。 */
  cpu_.setDecimalMode(true);
  cpu_.setCmos(variant.isEnhanced);
  /* 键盘的自动重复由 IOU 的视频计数驱动：计数从时钟归零起自由运行。 */
  keyboard_.attachRepeatTimer(scheduler_, MASTER_TICKS_PER_LINE * logic::hardware::VideoApple2::SCANLINES_PER_FRAME);
  /* 真机每行 65 个周期里最后一个被拉长 2 拍：行内相位落在最后一格（≥64×14）的周期占 16 拍。 */
  cpu_.setCycleTicks([this] { return scheduler_.now() % MASTER_TICKS_PER_LINE >= (CYCLES_PER_LINE - 1) * CPU_TICKS_PER_CYCLE ? CPU_TICKS_PER_CYCLE + LINE_STRETCH_TICKS : CPU_TICKS_PER_CYCLE; });
  board_.setVideo(&video_);
  video_.setCharacterGenerator(variant.isEnhanced ? apple2e_charset::ENHANCED_CHARSET : apple2e_charset::ORIGINAL_CHARSET);
  video_.setBlankingAddressOffset(false);
  if (withZ80Card) {
    /* Z80 每个 T 状态占 7 个主时钟拍（约 2.045 MHz，6502 的 2 倍），卡挂在槽 4。 */
    z80Card_.emplace(cpuBus_, scheduler_, 4, 7);
    board_.setZ80Card(&*z80Card_);
    cpu_.setYield([this] { return z80Card_->z80Active(); });
  }
  if (withRamCard) {
    ramCard_.emplace(4);
    board_.setRamCard(&*ramCard_);
  }
  debug_.setVideoPosition([this] { return hw::VideoPosition{video_.frameCount(), video_.scanline(), 0}; });
  cpuBus_.mount(0x0000, 0xFFFF, board_);
  disk_.attachDrive(floppy_.get(), 0);
  disk_.attachDrive(floppyB_.get(), 1);
  floppy_->attach(this, floppyActivity == nullptr ? std::function<void(bool)>() : [floppyActivity](bool on) { floppyActivity->motorChanged(0, on); });
  floppyB_->attach(this, floppyActivity == nullptr ? std::function<void(bool)>() : [floppyActivity](bool on) { floppyActivity->motorChanged(1, on); });
}

Apple2eMachine::~Apple2eMachine() {
  /* 软驱与磁带机在主机之外继续存在：只解除自己的接入，盘片与磁带留在里面。 */
  floppy_->detach(this);
  floppyB_->detach(this);
  try {
    tapeDeck_->unbind(scheduler_);
  } catch (...) {
    /* 析构时无法再报告，录音文件保留已写入的部分。 */
  }
}

void Apple2eMachine::powerOn() {
  /* 磁带机先从旧时钟上解除（先停止，录音在这里写完）。 */
  tapeDeck_->unbind(scheduler_);
  /* 时钟先归零并丢弃旧事件，各设备复位时再登记自己的事件；CPU 最后复位，复位序列会推进时钟。 */
  scheduler_.reset();
  /* 磁带机在时钟归零之后再接上，它的时间基准才随时钟一起归零。 */
  tapeDeck_->bind(scheduler_, MASTER_CLOCK_HZ);
  tapeDeck_->setAudioRate(logic::hardware::Apu2a03::SAMPLE_RATE);
  keyboard_.powerOn();
  speaker_.reset();
  board_.reset(true);
  disk_.reset(true);
  video_.reset(true);
  if (z80Card_) z80Card_->reset();
  if (ramCard_) ramCard_->powerOn();
  poweredOn_ = true;
  debug_.clearStopState();
  cpu_.reset(true);
  debug_.discardPendingHit();
}

void Apple2eMachine::powerOff() {
  poweredOn_ = false;
  video_.halt();
  /* 断电时磁带机停止并断开，磁带留在里面；软驱马达停转。 */
  tapeDeck_->unbind(scheduler_);
  disk_.reset(true);
}

void Apple2eMachine::softReset() {
  if (!poweredOn_) return;
  board_.reset(false);
  disk_.reset(false);
  video_.reset(false);
  if (z80Card_) z80Card_->reset();
  if (ramCard_) ramCard_->reset();
  cpu_.reset(false);
  debug_.clearStopState();
}

void Apple2eMachine::advanceCpu(hw::MasterTime ticks) {
  const hw::MasterTime end = scheduler_.now() + ticks;
  while (scheduler_.now() < end) {
    const hw::MasterTime remain = end - scheduler_.now();
    if (z80Card_ && z80Card_->z80Active()) {
      z80Card_->runZ80(remain);
    } else {
      const hw::MasterTime cycles = (remain + CPU_TICKS_PER_CYCLE - 1) / CPU_TICKS_PER_CYCLE;
      cpu_.run(static_cast<std::uint32_t>(cycles));
    }
  }
}

void Apple2eMachine::run(hw::MasterTime ticks) {
  if (!poweredOn_ || ticks <= 0) return;
  advanceCpu(ticks);
}

void Apple2eMachine::runFrame() {
  if (!poweredOn_) return;
  const std::uint64_t target = video_.frameCount() + 1;
  while (video_.frameCount() < target) {
    if (debug_.stopAtExecuteBreakpoint()) return;
    if (z80Card_ && z80Card_->z80Active()) {
      z80Card_->runZ80(MASTER_TICKS_PER_LINE);
      if (debug_.hasPendingHit()) return;
      continue;
    }
    debug_.beforeInstruction();
    cpu_.run(1);
    if (debug_.hasPendingHit()) return;
  }
}

void Apple2eMachine::takeAudio(std::vector<float>& samples) {
  speaker_.take(samples, scheduler_.now());
  tapeDeck_->mixAudio(samples);
}

/* ---------------------------------------------------------------- 存档与读档 */

namespace {

/** 存档里主机型号的名字。 */
constexpr std::string_view APPLE2E_STATE_MACHINE = "apple2e";

}  /* namespace */

/** 顺序与约定同 Apple2Machine::saveState。 */
std::vector<std::uint8_t> Apple2eMachine::saveState() const {
  if (!poweredOn_) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "主机没有通电，不能存档");
  hw::StateWriter out;
  out.section(hw::stateTag("A2EM"));
  out.text(std::string(APPLE2E_STATE_MACHINE));
  out.i64(scheduler_.now());
  out.u64(scheduler_.nextEventId());
  out.boolean(z80Card_.has_value());
  out.boolean(ramCard_.has_value());
  saveFloppyIdentity(out, *floppy_);
  saveFloppyIdentity(out, *floppyB_);
  saveTapeIdentity(out, *tapeDeck_);
  irq_.saveState(out);
  nmi_.saveState(out);
  rdy_.saveState(out);
  cpuBus_.saveState(out);
  slot_.saveState(out);
  keyboard_.saveState(out);
  speaker_.saveState(out);
  disk_.saveState(out);
  board_.saveState(out);
  video_.saveState(out);
  cpu_.saveState(out);
  if (z80Card_) z80Card_->saveState(out);
  if (ramCard_) ramCard_->saveState(out);
  return out.take();
}

void Apple2eMachine::loadState(std::span<const std::uint8_t> state) {
  hw::StateReader in(state);
  in.section(hw::stateTag("A2EM"));
  if (in.text() != APPLE2E_STATE_MACHINE) throw hw::StateReader::corrupt("存档不是苹果 IIe 的存档");
  const hw::MasterTime now = in.i64();
  const hw::EventId nextEventId = in.u64();
  /* 插的卡必须与存档时一致；这些检查也在改动任何状态之前。 */
  const bool withZ80Card = in.boolean();
  const bool withRamCard = in.boolean();
  if (withZ80Card != z80Card_.has_value() || withRamCard != ramCard_.has_value()) throw hw::StateReader::corrupt("Z80 卡或汉卡的插法与存档不同");
  checkFloppyIdentity(in, *floppy_, "软驱 A");
  checkFloppyIdentity(in, *floppyB_, "软驱 B");
  parallel_.reset();
  board_.resetPrinter();
  tapeDeck_->unbind(scheduler_);
  const TapeIdentity tape = loadTapeIdentity(in, *tapeDeck_);
  scheduler_.restoreClock(now, nextEventId);
  irq_.loadState(in);
  nmi_.loadState(in);
  rdy_.loadState(in);
  cpuBus_.loadState(in);
  slot_.loadState(in);
  keyboard_.loadState(in);
  speaker_.loadState(in);
  disk_.loadState(in);
  board_.loadState(in);
  video_.loadState(in);
  cpu_.loadState(in);
  if (z80Card_) z80Card_->loadState(in);
  if (ramCard_) ramCard_->loadState(in);
  in.finish();
  tapeDeck_->bind(scheduler_, MASTER_CLOCK_HZ);
  tapeDeck_->setAudioRate(logic::hardware::Apu2a03::SAMPLE_RATE);
  applyTapeIdentity(tape, *tapeDeck_);
  poweredOn_ = true;
  debug_.clearStopState();
  debug_.discardPendingHit();
}

void Apple2eMachine::setButtons(unsigned port, std::uint8_t buttons) {
  if (port >= 1) throw shared::CoreError(hw::ERROR_PORT_NOT_FOUND, "苹果 IIe 只有 1 个手柄口，编号为 0");
  board_.setPaddles(buttons);
}

/* ---------------------------------------------------------------- 输入 */

void Apple2eMachine::input(const hw::InputEvent& event) {
  /* 键位表里没有的键与鼠标事件丢弃。 */
  if (const auto* key = std::get_if<hw::KeyInput>(&event)) keyboard_.setKey(key->code, key->down);
}

/* ---------------------------------------------------------------- 调试接口 */

std::vector<hw::MemorySpace> Apple2eMachine::memorySpaces() const {
  std::vector<hw::MemorySpace> spaces = {
      {"cpu", "CPU 总线 $0000-$FFFF：读不产生副作用，软开关与 I/O 读出 0；写经真实的总线，与 CPU 写一样有副作用", CPU_SPACE_SIZE, true},
      {"board.ram", "主存（48K，$0000-$BFFF）", Apple2eBoard::RAM_SIZE, true},
      {"board.aux", "辅存（扩展 80 列卡的 64K 中 $0000-$BFFF 的 48K）", Apple2eBoard::RAM_SIZE, true},
      {"board.languageCard", "主存的语言卡存储（16K：bank 1 的 4K、bank 2 的 4K 与 $E000-$FFFF 的 8K）", Apple2eBoard::LANGUAGE_CARD_SIZE, true},
      {"board.auxLanguageCard", "辅存的语言卡存储（16K，布局同主存的）", Apple2eBoard::LANGUAGE_CARD_SIZE, true},
      {"board.rom", "系统 ROM（16K，$C000-$FFFF，前 4K 是内部 ROM），只读", board_.rom().size(), false},
      {"board.prom", "Disk II 接口卡的引导 PROM（256 字节，槽 6），只读", apple2e_prom::BOOT_16.size(), false},
  };
  if (ramCard_) spaces.push_back({"board.ramCard", "汉卡的内存（128K，8 块×16K，上电预装字库）", RamCard128::MEMORY_SIZE, true});
  return spaces;
}

void Apple2eMachine::readMemory(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) {
  const auto copyFrom = [&](const std::vector<std::uint8_t>& bytes) {
    checkRange(space, bytes.size(), address, out.size());
    std::copy_n(bytes.begin() + address, out.size(), out.begin());
  };
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, out.size());
    for (std::size_t index = 0; index < out.size(); ++index) out[index] = cpuBus_.peek(static_cast<std::uint16_t>(address + index));
  } else if (space == "board.ram") {
    copyFrom(board_.ram());
  } else if (space == "board.aux") {
    copyFrom(board_.auxRam());
  } else if (space == "board.languageCard") {
    copyFrom(board_.languageCard());
  } else if (space == "board.auxLanguageCard") {
    copyFrom(board_.auxLanguageCard());
  } else if (space == "board.ramCard" && ramCard_) {
    copyFrom(ramCard_->memory());
  } else if (space == "board.rom") {
    copyFrom(board_.rom());
  } else if (space == "board.prom") {
    checkRange(space, apple2e_prom::BOOT_16.size(), address, out.size());
    std::copy_n(apple2e_prom::BOOT_16.begin() + address, out.size(), out.begin());
  } else {
    unknownSpace(space);
  }
}

void Apple2eMachine::writeMemory(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) {
  /* 调试写入不触发读写断点，也不进记录。 */
  const CpuDebugKit::Suspend suspend(debug_, true);
  const auto copyTo = [&](std::vector<std::uint8_t>& target) {
    checkRange(space, target.size(), address, bytes.size());
    std::copy(bytes.begin(), bytes.end(), target.begin() + address);
  };
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) cpuBus_.write(static_cast<std::uint16_t>(address + index), bytes[index]);
  } else if (space == "board.ram") {
    copyTo(board_.ram());
  } else if (space == "board.aux") {
    copyTo(board_.auxRam());
  } else if (space == "board.languageCard") {
    copyTo(board_.languageCard());
  } else if (space == "board.auxLanguageCard") {
    copyTo(board_.auxLanguageCard());
  } else if (space == "board.ramCard" && ramCard_) {
    copyTo(ramCard_->memory());
  } else if (space == "board.rom") {
    throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 board.rom 是只读的");
  } else if (space == "board.prom") {
    throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 board.prom 是只读的");
  } else {
    unknownSpace(space);
  }
}

hw::AddressTarget Apple2eMachine::resolve(std::string_view space, std::uint32_t address) const {
  if (space != "cpu") unknownSpace(space);
  checkRange(space, CPU_SPACE_SIZE, address, 1);
  const Apple2eBoard::Location where = board_.locateRead(static_cast<std::uint16_t>(address));
  switch (where.kind) {
    case Apple2eBoard::Location::Kind::Ram:
      return {"ram", "board.ram", where.offset, "主存"};
    case Apple2eBoard::Location::Kind::AuxRam:
      return {"ram", "board.aux", where.offset, "辅存"};
    case Apple2eBoard::Location::Kind::LanguageCard:
      return {"ram", "board.languageCard", where.offset, "语言卡存储（主存）"};
    case Apple2eBoard::Location::Kind::AuxLanguageCard:
      return {"ram", "board.auxLanguageCard", where.offset, "语言卡存储（辅存）"};
    case Apple2eBoard::Location::Kind::RamCard:
      return {"ram", "board.ramCard", where.offset, "汉卡内存"};
    case Apple2eBoard::Location::Kind::Rom:
      return {"rom", "board.rom", where.offset, "系统 ROM（$C000-$FFFF）"};
    case Apple2eBoard::Location::Kind::BootProm:
      return {"rom", "board.prom", where.offset, "Disk II 接口卡的引导 PROM（槽 6）"};
    case Apple2eBoard::Location::Kind::PrinterRom:
      return {"none", "", 0, "打印机接口卡的驱动程序（槽 1）"};
    case Apple2eBoard::Location::Kind::Register:
      return {"register", "board.registers", where.offset, "软开关与 I/O（$C000-$C0FF 与打印机接口卡的状态寄存器）"};
    case Apple2eBoard::Location::Kind::None:
      break;
  }
  return {"none", "", 0, "没有设备，读到总线上最近的值"};
}

std::vector<std::string> Apple2eMachine::stateModules() const {
  if (z80Card_) return {"cpu", "z80", "board", "disk"};
  return {"cpu", "board", "disk"};
}

std::vector<hw::StateField> Apple2eMachine::readState(std::string_view module) const {
  if (module == "cpu") return debug_.readCpuState();
  if (module == "z80" && z80Card_) {
    const auto r = z80Card_->core().registers();
    return {field("active", z80Card_->z80Active() ? 1 : 0, "Z80 是否活动（6502 挂起）"),
            field("pc", r.pc, "程序计数器"),
            field("sp", r.sp, "栈指针"),
            field("af", (r.a << 8) | r.f, "A 与标志"),
            field("bc", (r.b << 8) | r.c, "BC"),
            field("de", (r.d << 8) | r.e, "DE"),
            field("hl", (r.h << 8) | r.l, "HL"),
            field("ix", r.ix, "IX"),
            field("iy", r.iy, "IY")};
  }
  if (module == "board") {
    const Apple2eBoard::Switches& state = board_.switches();
    return {field("text", state.text ? 1 : 0, "文本模式（$C050 关、$C051 开）"),
            field("mixed", state.mixed ? 1 : 0, "混合模式（$C052 关、$C053 开）"),
            field("page2", state.page2 ? 1 : 0, "第 2 页（$C054 关、$C055 开）"),
            field("hires", state.hires ? 1 : 0, "高分辨率（$C056 关、$C057 开）"),
            field("store80", state.store80 ? 1 : 0, "80STORE（$C000 关、$C001 开）"),
            field("ramRead", state.ramRead ? 1 : 0, "RAMRD：$0200-$BFFF 读辅存（$C002 关、$C003 开）"),
            field("ramWrite", state.ramWrite ? 1 : 0, "RAMWRT：$0200-$BFFF 写辅存（$C004 关、$C005 开）"),
            field("intCxRom", state.intCxRom ? 1 : 0, "INTCXROM：$C100-$CFFF 读内部 ROM（$C006 关、$C007 开）"),
            field("altZp", state.altZp ? 1 : 0, "ALTZP：零页、栈与语言卡用辅存（$C008 关、$C009 开）"),
            field("slotC3Rom", state.slotC3Rom ? 1 : 0, "SLOTC3ROM：$C300-$C3FF 读槽 ROM（$C00A 关、$C00B 开）"),
            field("column80", state.column80 ? 1 : 0, "80 列显示（$C00C 关、$C00D 开）"),
            field("altCharset", state.altCharset ? 1 : 0, "备用字符集（$C00E 关、$C00F 开）"),
            field("doubleHires", state.doubleHires ? 1 : 0, "双倍高分辨率（$C05E 开、$C05F 关）"),
            field("intC8Rom", state.intC8Rom ? 1 : 0, "INTC8ROM：$C800-$CFFF 读内部 ROM（读不到的锁存器）"),
            field("languageCardReadRam", state.lcReadRam ? 1 : 0, "语言卡读 RAM"),
            field("languageCardWriteRam", state.lcWriteRam ? 1 : 0, "语言卡写允许"),
            field("languageCardBank2", state.lcBank2 ? 1 : 0, "语言卡选 bank 2")};
  }
  if (module == "disk") {
    return {field("motor", disk_.motorOn() ? 1 : 0, "马达是否在转"),
            field("track", disk_.track(), "读头所在的磁道"),
            field("halfTrack", disk_.halfTrack(), "读头所在的半磁道位置"),
            field("writeMode", disk_.writeMode() ? 1 : 0, "写模式（Q7）"),
            field("loadMode", disk_.loadMode() ? 1 : 0, "装入态（Q6）"),
            field("phases", disk_.phases(), "四个相位磁铁的状态（位 0 到 3）")};
  }
  throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
}

void Apple2eMachine::writeState(std::string_view module, std::span<const hw::StateField> fields) {
  if (module == "board" || module == "disk") throw shared::CoreError(hw::ERROR_INVALID_STATE, std::string(module) + " 的状态只读");
  if (module == "z80" && z80Card_) {
    auto r = z80Card_->core().registers();
    for (const auto& f : fields) {
      const auto v = static_cast<std::uint16_t>(f.value);
      if (f.name == "pc") r.pc = v;
      else if (f.name == "sp") r.sp = v;
      else if (f.name == "af") { r.a = static_cast<std::uint8_t>(v >> 8); r.f = static_cast<std::uint8_t>(v); }
      else if (f.name == "bc") { r.b = static_cast<std::uint8_t>(v >> 8); r.c = static_cast<std::uint8_t>(v); }
      else if (f.name == "de") { r.d = static_cast<std::uint8_t>(v >> 8); r.e = static_cast<std::uint8_t>(v); }
      else if (f.name == "hl") { r.h = static_cast<std::uint8_t>(v >> 8); r.l = static_cast<std::uint8_t>(v); }
      else if (f.name == "ix") r.ix = v;
      else if (f.name == "iy") r.iy = v;
    }
    z80Card_->core().setRegisters(r);
    return;
  }
  if (module != "cpu") throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + std::string(module));
  debug_.writeCpuState(fields);
}

hw::StepResult Apple2eMachine::step(hw::StepUnit unit, std::uint64_t count, bool stopAtBreakpoints) {
  if (!poweredOn_ || count == 0) return {};
  return debug_.step(unit, count, stopAtBreakpoints,
                     {[&] {
                       if (z80Card_ && z80Card_->z80Active()) {
                         z80Card_->runZ80(7);  /* 一个 T 状态的预算：恰好跑一条 Z80 指令 */
                       } else {
                         cpu_.run(1);
                       }
                     },
                      [&] { return scheduler_.now(); }, [&] { return video_.frameCount(); }, [&] { return video_.scanline(); }});
}

std::vector<std::uint32_t> Apple2eMachine::colorTable() const { return logic::hardware::VideoApple2::loresColors(); }

}  /* namespace ember::bootstrap */
