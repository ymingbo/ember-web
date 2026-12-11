/*
 * ------------------------------------------------------------------------
 * 名称：cec.cpp
 * 说明：主机型号 cec（中华学习机 CEC-I、CEC-E、CEC-2000）的装配、电源、运行、输入与调试接口。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：整个 CPU 地址空间由主板译码（见 cec-board.hpp）；没有 PPU、APU 与中断源，
 *       画面由视频生成器按帧画出，声音只有一位扬声器与磁带。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/machines/cec/cec.hpp"

#include <algorithm>
#include <string>
#include <variant>

#include "bootstrap/machines/cec/cec-charset.hpp"
#include "bootstrap/machines/cec/cec-font.hpp"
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

CecMachine::CecMachine(std::vector<std::uint8_t> rom, std::shared_ptr<logic::hardware::TapeDeck> tapeDeck, hw::FloppyActivity* floppyActivity, std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive,
                         hw::PrinterOutput* printerOutput, bool withZ80Card, bool withRamCard, std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDriveB, CecModel model)
    : cartridgeIrq_(irq_),
      floppy_(floppyDrive != nullptr ? std::move(floppyDrive) : std::make_shared<logic::hardware::StandardFloppyDrive>()),
      floppyB_(floppyDriveB != nullptr ? std::move(floppyDriveB) : std::make_shared<logic::hardware::StandardFloppyDrive>()),
      tapeDeck_(tapeDeck != nullptr ? std::move(tapeDeck) : std::make_shared<logic::hardware::TapeDeck>()),
      speaker_(MASTER_CLOCK_HZ, logic::hardware::Apu2a03::SAMPLE_RATE),
      printer_(printerOutput != nullptr ? std::make_unique<logic::hardware::PrinterEscp>(scheduler_, *printerOutput, hardware::printerTimeoutTicks(MASTER_CLOCK_HZ)) : nullptr),
      parallel_(printer_ != nullptr ? static_cast<hw::ParallelPort&>(*printer_) : static_cast<hw::ParallelPort&>(nullParallel_)),
      disk_(scheduler_, DISK_BIT_TICKS, DISK_MOTOR_OFF_TICKS, logic::hardware::disk2::appleFormatOf),
      board_(std::move(rom), scheduler_, keyboard_, disk_, speaker_, *tapeDeck_, parallel_, CPU_TICKS_PER_CYCLE, model),
      video_(scheduler_, board_, MASTER_TICKS_PER_LINE, LINE_STRETCH_TICKS),
      cpu_(cpuBus_, scheduler_, hw::ClockDomain{CPU_TICKS_PER_CYCLE}, irq_, nmi_, rdy_),
      debug_(cpuBus_, cpu_) {
  /* 完整的 6502：ADC 与 SBC 支持十进制模式。 */
  cpu_.setDecimalMode(true);
  /* 真机每行 65 个周期里最后一个被拉长 2 拍：行内相位落在最后一格（≥64×14）的周期占 16 拍。 */
  cpu_.setCycleTicks([this] { return scheduler_.now() % MASTER_TICKS_PER_LINE >= (CYCLES_PER_LINE - 1) * CPU_TICKS_PER_CYCLE ? CPU_TICKS_PER_CYCLE + LINE_STRETCH_TICKS : CPU_TICKS_PER_CYCLE; });
  board_.setVideo(video_);
  video_.setCharacterRom(cec_charset::TEXT_CHARSET);
  if (withZ80Card) {
    /* Z80 每个 T 状态占 7 个主时钟拍；CEC-I 的扩展槽是槽 1，卡挂 $C1xx 的写。 */
    z80Card_.emplace(cpuBus_, scheduler_, 1, 7);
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

CecMachine::~CecMachine() {
  /* 软驱与磁带机在主机之外继续存在：只解除自己的接入，盘片与磁带留在里面。 */
  floppy_->detach(this);
  floppyB_->detach(this);
  try {
    tapeDeck_->unbind(scheduler_);
  } catch (...) {
    /* 析构时无法再报告，录音文件保留已写入的部分。 */
  }
}

void CecMachine::powerOn() {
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

void CecMachine::powerOff() {
  poweredOn_ = false;
  video_.halt();
  /* 断电时磁带机停止并断开，磁带留在里面；软驱马达停转。 */
  tapeDeck_->unbind(scheduler_);
  disk_.reset(true);
}

void CecMachine::softReset() {
  if (!poweredOn_) return;
  board_.reset(false);
  disk_.reset(false);
  video_.reset(false);
  if (z80Card_) z80Card_->reset();
  if (ramCard_) ramCard_->reset();
  cpu_.reset(false);
  debug_.clearStopState();
}

void CecMachine::advanceCpu(hw::MasterTime ticks) {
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

void CecMachine::run(hw::MasterTime ticks) {
  if (!poweredOn_ || ticks <= 0) return;
  advanceCpu(ticks);
}

void CecMachine::runFrame() {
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

void CecMachine::takeAudio(std::vector<float>& samples) {
  speaker_.take(samples, scheduler_.now());
  tapeDeck_->mixAudio(samples);
}

/* ---------------------------------------------------------------- 存档与读档 */

namespace {

/** 存档里主机型号的名字。 */
constexpr std::string_view CEC_STATE_MACHINE = "cec";

}  /* namespace */

/** 顺序与约定同 Apple2Machine::saveState；主板型号由主板的存档核对。 */
std::vector<std::uint8_t> CecMachine::saveState() const {
  if (!poweredOn_) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "主机没有通电，不能存档");
  hw::StateWriter out;
  out.section(hw::stateTag("CECM"));
  out.text(std::string(CEC_STATE_MACHINE));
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

void CecMachine::loadState(std::span<const std::uint8_t> state) {
  hw::StateReader in(state);
  in.section(hw::stateTag("CECM"));
  if (in.text() != CEC_STATE_MACHINE) throw hw::StateReader::corrupt("存档不是中华学习机的存档");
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

void CecMachine::setButtons(unsigned port, std::uint8_t buttons) {
  if (port >= 1) throw shared::CoreError(hw::ERROR_PORT_NOT_FOUND, "中华学习机只有 1 个手柄口，编号为 0");
  board_.setPaddles(buttons);
}

/* ---------------------------------------------------------------- 输入 */

void CecMachine::input(const hw::InputEvent& event) {
  /* 键位表里没有的键与鼠标事件丢弃。 */
  if (const auto* key = std::get_if<hw::KeyInput>(&event)) keyboard_.setKey(key->code, key->down);
}

/* ---------------------------------------------------------------- 调试接口 */

std::vector<hw::MemorySpace> CecMachine::memorySpaces() const {
  std::vector<hw::MemorySpace> spaces = {
      {"cpu", "CPU 总线 $0000-$FFFF：读不产生副作用，软开关与 I/O 读出 0；写经真实的总线，与 CPU 写一样有副作用", CPU_SPACE_SIZE, true},
      {"board.ram", "主存（64K）", CecBoard::RAM_SIZE, true},
      {"board.languageCard", "语言卡存储（16K：bank 1 的 4K、bank 2 的 4K 与 $E000-$FFFF 的 8K）", CecBoard::LANGUAGE_CARD_SIZE, true},
      {"board.rom", "ROM 文件原样：U7（32K）、U35（32K），接了汉字字库时后面是 U33（128K）与 U34（128K），只读", board_.rom().size(), false},
      {"board.font", "内置汉字字库（256K，只读，没有接 U33、U34 时汉字程序读这份）", cec_font::FONT_SIZE, false},
  };
  if (ramCard_) spaces.push_back({"board.ramCard", "汉卡的内存（128K，8 块×16K，上电预装字库）", RamCard128::MEMORY_SIZE, true});
  if (board_.hasAuxiliaryRam()) {
    spaces.push_back({"board.aux", "辅存（256K，四个 64K 的体，体号乘 64K 加 CPU 地址）", CecBoard::AUX_SIZE, true});
    spaces.push_back({"board.auxLanguageCard", "辅存的语言卡存储（16K，布局同 board.languageCard，不分体）", CecBoard::LANGUAGE_CARD_SIZE, true});
  }
  return spaces;
}

void CecMachine::readMemory(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) {
  const auto copyFrom = [&](const std::vector<std::uint8_t>& bytes) {
    checkRange(space, bytes.size(), address, out.size());
    std::copy_n(bytes.begin() + address, out.size(), out.begin());
  };
  if (space == "cpu") {
    checkRange(space, CPU_SPACE_SIZE, address, out.size());
    for (std::size_t index = 0; index < out.size(); ++index) out[index] = cpuBus_.peek(static_cast<std::uint16_t>(address + index));
  } else if (space == "board.ram") {
    copyFrom(board_.ram());
  } else if (space == "board.languageCard") {
    copyFrom(board_.languageCard());
  } else if (space == "board.ramCard" && ramCard_) {
    copyFrom(ramCard_->memory());
  } else if (space == "board.aux" && board_.hasAuxiliaryRam()) {
    copyFrom(board_.aux());
  } else if (space == "board.auxLanguageCard" && board_.hasAuxiliaryRam()) {
    copyFrom(board_.auxLanguageCard());
  } else if (space == "board.rom") {
    copyFrom(board_.rom());
  } else if (space == "board.font") {
    checkRange(space, cec_font::FONT_SIZE, address, out.size());
    std::copy_n(cec_font::HANZI_FONT.begin() + address, out.size(), out.begin());
  } else {
    unknownSpace(space);
  }
}

void CecMachine::writeMemory(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) {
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
  } else if (space == "board.languageCard") {
    copyTo(board_.languageCard());
  } else if (space == "board.ramCard" && ramCard_) {
    copyTo(ramCard_->memory());
  } else if (space == "board.aux" && board_.hasAuxiliaryRam()) {
    copyTo(board_.aux());
  } else if (space == "board.auxLanguageCard" && board_.hasAuxiliaryRam()) {
    copyTo(board_.auxLanguageCard());
  } else if (space == "board.rom") {
    throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 board.rom 是只读的");
  } else if (space == "board.font") {
    throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 board.font 是只读的");
  } else {
    unknownSpace(space);
  }
}

hw::AddressTarget CecMachine::resolve(std::string_view space, std::uint32_t address) const {
  if (space != "cpu") unknownSpace(space);
  checkRange(space, CPU_SPACE_SIZE, address, 1);
  const CecBoard::Location where = board_.locateRead(static_cast<std::uint16_t>(address));
  switch (where.kind) {
    case CecBoard::Location::Kind::Ram:
      return {"ram", "board.ram", where.offset, "主存"};
    case CecBoard::Location::Kind::LanguageCard:
      return {"ram", "board.languageCard", where.offset, "语言卡存储"};
    case CecBoard::Location::Kind::RamCard:
      return {"ram", "board.ramCard", where.offset, "汉卡内存"};
    case CecBoard::Location::Kind::AuxRam:
      return {"ram", "board.aux", where.offset, "辅存（当前选中的体）"};
    case CecBoard::Location::Kind::AuxLanguageCard:
      return {"ram", "board.auxLanguageCard", where.offset, "辅存的语言卡存储"};
    case CecBoard::Location::Kind::Rom:
      return {"rom", "board.rom", where.offset, "ROM（U7 低 16K 是 LOGO、高 16K 是监控与 CEC-BASIC，U35 低 16K 是汉字表、高 16K 是汉字程序与槽 ROM，U33 与 U34 是汉字字库）"};
    case CecBoard::Location::Kind::Register:
      return {"register", "board.registers", where.offset, "软开关与 I/O（$C000-$C0FF 与打印机接口卡的状态寄存器）"};
    case CecBoard::Location::Kind::Font:
      return {"rom", "board.font", where.offset, "内置汉字字库（没有接 U33、U34 时）"};
    case CecBoard::Location::Kind::PrinterRom:
      return {"none", "", 0, "打印机接口卡的驱动程序（槽 1）"};
    case CecBoard::Location::Kind::None:
      break;
  }
  return {"none", "", 0, "没有设备，读到总线上最近的值"};
}

std::vector<std::string> CecMachine::stateModules() const {
  if (z80Card_) return {"cpu", "z80", "board", "disk"};
  return {"cpu", "board", "disk"};
}

std::vector<hw::StateField> CecMachine::readState(std::string_view module) const {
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
    const CecBoard::Switches& state = board_.switches();
    std::vector<hw::StateField> fields = {
        field("text", state.text ? 1 : 0, "文本模式（$C050 关、$C051 开）"),
        field("mixed", state.mixed ? 1 : 0, "混合模式（$C052 关、$C053 开）"),
        field("page2", state.page2 ? 1 : 0, "第 2 页（$C054 关、$C055 开）"),
        field("hires", state.hires ? 1 : 0, "高分辨率（$C056 关、$C057 开）"),
        field("ramRead", state.ramRead ? 1 : 0, "辅存读开关（$C002 关、$C003 开）"),
        field("ramWrite", state.ramWrite ? 1 : 0, "辅存写开关（$C004 关、$C005 开）"),
        field("internalRom", state.internalRom ? 1 : 0, "内部 ROM 开关（$C006 关、$C007 开）"),
        field("altZeroPage", state.altZeroPage ? 1 : 0, "辅助零页开关（$C008 关、$C009 开），为 1 且语言卡读 RAM 时 $D000-$FFFF 读汉字程序（CEC-2000 的 IIe 兼容模式读辅存的语言卡存储）"),
        field("slotThreeRom", state.slotThreeRom ? 1 : 0, "槽 3 ROM 开关（$C00A 关、$C00B 开）"),
        field("languageCardReadRam", state.lcReadRam ? 1 : 0, "语言卡读 RAM"),
        field("languageCardWriteRam", state.lcWriteRam ? 1 : 0, "语言卡写允许"),
        field("languageCardBank2", state.lcBank2 ? 1 : 0, "语言卡选 bank 2"),
        field("aux", state.aux, "$C0B0 寄存器：位 0 到 3 字库页，位 4 允许彩色，位 5 选 LOGO 或汉字表")};
    if (board_.hasAuxiliaryRam()) {
      fields.push_back(field("auxMap", state.auxMap, "$C071 寄存器：位 7 为 1 是 CEC 模式、为 0 是 IIe 兼容模式，低 4 位选辅存的体（0 到 3 有存储）"));
      fields.push_back(field("store80", state.store80 ? 1 : 0, "80 列存储开关（$C000 关、$C001 开）"));
      fields.push_back(field("column80", state.column80 ? 1 : 0, "80 列显示（$C00C 关、$C00D 开）"));
      fields.push_back(field("doubleHires", state.doubleHires ? 1 : 0, "双倍高分辨率（$C05E 开、$C05F 关）"));
      fields.push_back(field("ioUdis", state.ioUdis ? 1 : 0, "IOUDIS（$C07F 写开、$C07E 写关）"));
    }
    return fields;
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

void CecMachine::writeState(std::string_view module, std::span<const hw::StateField> fields) {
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

hw::StepResult CecMachine::step(hw::StepUnit unit, std::uint64_t count, bool stopAtBreakpoints) {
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

std::vector<std::uint32_t> CecMachine::colorTable() const { return logic::hardware::VideoApple2::loresColors(); }

}  /* namespace ember::bootstrap */
