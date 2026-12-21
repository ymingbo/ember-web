/*
 * ------------------------------------------------------------------------
 * 名称：pyramid.hpp
 * 说明：主机型号 pec9588（金字塔 PEC-9588 学习机）
 *       与 pec586（金字塔 PEC-586(686) 学习机）的装配：
 *       2K 内部 RAM、2C02 PPU、2A03 APU、精灵 DMA、手柄口、键盘、磁带机、并口打印机、主板，
 *       以及 pec9588 的 5.25 英寸软驱。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：时钟：主时钟 26,601,712 Hz，CPU 15 分频（约 1.7734 MHz），PPU 5 分频，每帧 312 行、
 *       vblank 从第 291 行起、没有奇数帧跳点（50 Hz，Dendy 时序）；
 *       APU 用 NTSC 周期表；
 *       CPU 总线：$0000-$1FFF 内部 RAM（2K 镜像）、$2000-$3FFF PPU、$4000-$4013 与 $4015 APU、
 *       $4014 精灵 DMA、$4016-$4017 手柄口与键盘（写 $4017 同时转给 APU 的帧计数器）、
 *       $4020-$FFFF 主板（见 pyramid-board.hpp）；
 *       PPU 总线：$0000-$3EFF 由主板译码，调色板在 PPU 内；
 *       整机机型没有卡带，Machine 契约要求的卡槽是一个空的、不挂载的卡槽；
 *       磁带机与软驱 A 是独立于主机的设备，由外面创建并在多台主机之间共用，主机通电时接上磁带机；
 *       只有 pec9588 接软驱：软驱控制器 Disk2 经主板挂在 $5600-$56FF，pec586 没有软驱；
 *       具体实现只在这里创建并连线，模块之间不互相引用。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bootstrap/hardware/input-port.hpp"
#include "bootstrap/hardware/port-devices.hpp"
#include "bootstrap/hardware/ports/keyboard-lines.hpp"
#include "bootstrap/hardware/debug/cpu-debug-kit.hpp"
#include "bootstrap/machines/common/pad-apu-port.hpp"
#include "bootstrap/machines/pyramid/pyramid-board.hpp"
#include "contracts/hardware/floppy-activity.hpp"
#include "contracts/hardware/machine.hpp"
#include "logic/hardware/apu-2a03/apu-2a03.hpp"
#include "logic/hardware/bus/mapped-bus.hpp"
#include "logic/hardware/cartridge-slot/standard-cartridge-slot.hpp"
#include "logic/hardware/cpu-6502/cpu-6502.hpp"
#include "logic/hardware/disk2/disk2.hpp"
#include "logic/hardware/dma-2a03/dma-2a03.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/joypad/joypad.hpp"
#include "logic/hardware/keyboard-pyramid/keyboard-pyramid.hpp"
#include "logic/hardware/lines/line-output.hpp"
#include "logic/hardware/lines/wired-or-line.hpp"
#include "logic/hardware/pad-2a03/pad-2a03.hpp"
#include "logic/hardware/ppu-2c02/ppu-2c02.hpp"
#include "logic/hardware/printer-escp/printer-escp.hpp"
#include "logic/hardware/ram/ram-block.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/tape-deck/tape-deck.hpp"

namespace ember::bootstrap {

/** 金字塔学习机。 */
class PyramidMachine final : public contracts::hardware::Machine, private contracts::hardware::MachineDebugger {
 public:
  /** 主时钟频率（赫兹）。 */
  static constexpr double MASTER_CLOCK_HZ = 26'601'712.0;
  /** 每个 CPU 周期的主时钟周期数。 */
  static constexpr contracts::hardware::MasterTime CPU_TICKS_PER_CYCLE = 15;
  /** 每个 PPU 点的主时钟周期数。 */
  static constexpr contracts::hardware::MasterTime PPU_TICKS_PER_DOT = 5;
  /** 上电后 PPU 第 0 点相对时间 0 的延迟（主时钟周期数）。 */
  static constexpr contracts::hardware::MasterTime PPU_PHASE_TICKS = 0;
  /** 每帧的行数与 vblank 起始行。 */
  static constexpr int SCANLINES_PER_FRAME = 312;
  static constexpr int VBLANK_LINE = 291;
  /** 软驱盘片上一个位的时间：8 个 CPU 周期（RWTS 每 64 周期写一个字节，读写节拍都按它定）。 */
  static constexpr double DISK_BIT_TICKS = 8.0 * CPU_TICKS_PER_CYCLE;
  /** 马达关指令之后到真正停转的时间：1 秒（主时钟周期数）。 */
  static constexpr contracts::hardware::MasterTime DISK_MOTOR_OFF_TICKS = 26'601'712;

  /**
   * @param model 主板型号。
   * @param rom 程序 ROM 的内容，大小必须是 512K（不含 iNES 文件头）。
   * @param tapeDeck 磁带机：独立于主机的设备，由外面创建并在多台主机之间共用，
   *   主机通电时接上它；为空时主机自己带一台（测试用）。
   * @param printerOutput 打印机输出的页交给它，必须活到主机销毁；为空时并口不接打印机。
   * @param floppyActivity 软驱马达开关变化时通知它，必须活到主机销毁；为空时不通知。
   *        pec586 没有软驱，不用。
   * @param floppyDrive 软驱 A：独立于主机的设备，由外面创建并在多台主机之间共用。
   *        pec9588 创建时接入、销毁时解除，盘片留在里面；为空时主机自己带一个（测试用）。
   * @param cards 扩展槽配置：只有 pec9388 与 pec9588 有扩展槽（槽 2、槽 3），里面只插 ROM 卡。
   * @throws shared::CoreError hardware.invalidArgument：ROM 大小不对。
   */
  PyramidMachine(PyramidBoard::Model model, std::vector<std::uint8_t> rom, std::shared_ptr<logic::hardware::TapeDeck> tapeDeck = nullptr, contracts::hardware::PrinterOutput* printerOutput = nullptr,
                 contracts::hardware::FloppyActivity* floppyActivity = nullptr, std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive = nullptr, const contracts::hardware::SlotCardConfig& cards = {});
  ~PyramidMachine() override;

  PyramidMachine(const PyramidMachine&) = delete;
  PyramidMachine& operator=(const PyramidMachine&) = delete;

  void powerOn() override;
  void powerOff() override;
  void softReset() override;
  [[nodiscard]] bool isPoweredOn() const override { return poweredOn_; }
  void run(contracts::hardware::MasterTime ticks) override;
  void runFrame() override;
  [[nodiscard]] contracts::hardware::FrameBuffer frame() const override { return ppu_.frame(); }
  [[nodiscard]] double framesPerSecond() const override { return MASTER_CLOCK_HZ / (static_cast<double>(PPU_TICKS_PER_DOT) * 341.0 * SCANLINES_PER_FRAME); }
  [[nodiscard]] std::optional<contracts::hardware::Region> fixedRegion() const override { return contracts::hardware::Region::Dendy; }
  [[nodiscard]] unsigned audioSampleRate() const override { return logic::hardware::Apu2a03::SAMPLE_RATE; }
  void takeAudio(std::vector<float>& samples) override;
  void setButtons(unsigned port, std::uint8_t buttons) override;
  void setPortDevice(std::string_view port, std::string_view device) override;
  [[nodiscard]] unsigned padPortCount() const override { return static_cast<unsigned>(joypads_.size()); }
  void input(const contracts::hardware::InputEvent& event) override;
  /** 金字塔学习机的键盘属于机器。 */
  [[nodiscard]] bool keyboardIsMachineInput() const override { return true; }
  [[nodiscard]] std::vector<contracts::hardware::PadOccupancy> padOccupancies() const override { return inputPort_.occupancies(); }
  [[nodiscard]] contracts::hardware::CpuRegisters cpuRegisters() const override { return cpu_.registers(); }
  [[nodiscard]] const contracts::hardware::Clock& clock() const override { return scheduler_; }
  contracts::hardware::CartridgeSlot& cartridgeSlot() override { return slot_; }
  contracts::hardware::IrqOutput& cartridgeIrq() override { return cartridgeIrq_; }
  contracts::hardware::MachineDebugger* debugger() override { return this; }
  contracts::hardware::PrinterControl* printer() override { return printer_.get(); }
  contracts::hardware::TapeControl* tape() override { return tapeDeck_.get(); }
  [[nodiscard]] unsigned floppyDriveCount() const override { return hasFloppy_ ? 1 : 0; }
  contracts::hardware::FloppyDrive* floppyDrive(unsigned index) override { return hasFloppy_ && index == 0 ? floppy_.get() : nullptr; }
  [[nodiscard]] bool supportsState() const override { return true; }
  void releaseKeys() override { keyboard_.releaseAll(); }
  [[nodiscard]] std::vector<std::uint8_t> saveState() const override;
  void loadState(std::span<const std::uint8_t> state) override;

  /* 测试与调试用 */
  [[nodiscard]] logic::hardware::Ppu2c02& ppu() { return ppu_; }
  [[nodiscard]] const logic::hardware::Ppu2c02& ppu() const { return ppu_; }
  [[nodiscard]] logic::hardware::Apu2a03& apu() { return apu_; }
  [[nodiscard]] PyramidBoard& board() { return board_; }
  [[nodiscard]] const PyramidBoard& board() const { return board_; }
  [[nodiscard]] logic::hardware::KeyboardPyramid& keyboard() { return keyboard_; }
  [[nodiscard]] logic::hardware::Disk2& disk2() { return disk2_; }
  /** 2K 内部 RAM。 */
  [[nodiscard]] const contracts::hardware::StorageRegion& internalRam() const { return ram_; }
  /** 不经 CPU 读 CPU 总线，读不改变状态。 */
  std::uint8_t peekCpuBus(std::uint16_t address) { return cpuBus_.peek(address); }

 private:
  /** PEC-9588 的打印机就绪线：读 $4017 的位 2，打印机就绪时为 1；其他型号不接。 */
  class PrinterReadyLine final : public contracts::hardware::InputPortDevice {
   public:
    explicit PrinterReadyLine(const PyramidBoard& board) : board_(board) {}
    void write(std::uint16_t /*address*/, std::uint8_t /*value*/) override {}
    contracts::hardware::BusRead read(std::uint16_t address) override;

   private:
    /** 主板，取型号与打印机是否就绪。 */
    const PyramidBoard& board_;
  };

  /** PEC-9388 的键盘线：写 $4016 给键盘选行列，读 $4017 时按下的键读作位 1、4、6 同为 1。 */
  class Pec9388KeyLines final : public contracts::hardware::InputPortDevice {
   public:
    explicit Pec9388KeyLines(logic::hardware::KeyboardPyramid& keyboard) : keyboard_(keyboard) {}
    void write(std::uint16_t address, std::uint8_t value) override;
    contracts::hardware::BusRead read(std::uint16_t address) override;

   private:
    logic::hardware::KeyboardPyramid& keyboard_;
  };

  /** $4016 上的磁带线：读出值的 inputMask 位是磁带输入，写入值的 outputMask 位驱动磁带输出（PEC-9388 读位 7；系统汉字卡读位 2、写位 1）。 */
  class TapeLine4016 final : public contracts::hardware::InputPortDevice {
   public:
    explicit TapeLine4016(contracts::hardware::TapeLine& tape) : tape_(tape) {}
    void configure(std::uint8_t inputMask, std::uint8_t outputMask) {
      inputMask_ = inputMask;
      outputMask_ = outputMask;
    }
    void write(std::uint16_t address, std::uint8_t value) override;
    contracts::hardware::BusRead read(std::uint16_t address) override;

   private:
    contracts::hardware::TapeLine& tape_;
    std::uint8_t inputMask_{0};
    std::uint8_t outputMask_{0};
  };

  /* MachineDebugger */
  [[nodiscard]] std::vector<contracts::hardware::MemorySpace> memorySpaces() const override;
  void readMemory(std::string_view space, std::uint32_t address, std::span<std::uint8_t> out) override;
  void writeMemory(std::string_view space, std::uint32_t address, std::span<const std::uint8_t> bytes) override;
  [[nodiscard]] contracts::hardware::AddressTarget resolve(std::string_view space, std::uint32_t address) const override;
  [[nodiscard]] std::vector<std::string> stateModules() const override;
  [[nodiscard]] std::vector<contracts::hardware::StateField> readState(std::string_view module) const override;
  void writeState(std::string_view module, std::span<const contracts::hardware::StateField> fields) override;
  contracts::hardware::StepResult step(contracts::hardware::StepUnit unit, std::uint64_t count, bool stopAtBreakpoints) override;
  contracts::hardware::Breakpoint addBreakpoint(contracts::hardware::BreakpointKind kind, std::uint16_t first, std::uint16_t last, const std::string& condition) override { return debug_.addBreakpoint(kind, first, last, condition); }
  std::optional<contracts::hardware::Breakpoint> updateBreakpoint(std::uint32_t id, std::optional<bool> enabled, const std::optional<std::string>& condition) override { return debug_.updateBreakpoint(id, enabled, condition); }
  bool removeBreakpoint(std::uint32_t id) override { return debug_.removeBreakpoint(id); }
  std::size_t clearBreakpoints() override { return debug_.clearBreakpoints(); }
  [[nodiscard]] std::vector<contracts::hardware::Breakpoint> breakpoints() const override { return debug_.breakpoints(); }
  std::optional<contracts::hardware::BreakpointHit> takeBreakpointHit() override { return debug_.takeBreakpointHit(); }
  std::uint32_t startRecorder(const contracts::hardware::RecorderSpec& spec) override { return debug_.startRecorder(spec); }
  contracts::hardware::RecorderOutput stopRecorder(std::uint32_t id) override { return debug_.stopRecorder(id); }
  [[nodiscard]] contracts::hardware::RecorderSlice readRecorder(std::uint32_t id, std::uint64_t from, std::uint32_t maxLines) const override { return debug_.readRecorder(id, from, maxLines); }
  [[nodiscard]] std::vector<contracts::hardware::DisassembledInstruction> disassemble(std::uint16_t address, std::uint32_t count) override { return debug_.disassemble(address, count); }
  void startCdl(std::size_t size, contracts::hardware::CdlResolver resolver) override { debug_.startCdl(size, std::move(resolver)); }
  void stopCdl() override { debug_.stopCdl(); }
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> cdlFlags() const override { return debug_.cdlFlags(); }
  [[nodiscard]] std::vector<contracts::hardware::CallFrame> callStack() const override { return debug_.callStack(); }
  void startProfiler() override { debug_.startProfiler(); }
  void stopProfiler() override { debug_.stopProfiler(); }
  [[nodiscard]] std::optional<contracts::hardware::ProfileReport> profile() const override { return debug_.profile(); }
  void startEventLog(std::uint32_t maxEvents) override { debug_.startEventLog(maxEvents); }
  void stopEventLog() override { debug_.stopEventLog(); }
  [[nodiscard]] std::optional<contracts::hardware::EventLogOutput> eventLog(std::optional<std::uint64_t> fromFrame, std::uint32_t maxEvents) const override { return debug_.eventLog(fromFrame, maxEvents); }
  contracts::hardware::DebugExtensions* extensions() override { return &debug_; }
  [[nodiscard]] std::vector<std::uint32_t> colorTable() const override {
    const auto table = ppu_.colorTable();
    return {table.begin(), table.end()};
  }

  logic::hardware::MasterScheduler scheduler_;
  logic::hardware::WiredOrIrqLine irq_;
  logic::hardware::WiredOrIrqLine nmi_;
  logic::hardware::WiredOrRdyLine rdy_;
  /** 卡槽的 IRQ 引脚（整机机型没有卡带，只为满足 Machine 契约）。 */
  logic::hardware::LineIrqOutput cartridgeIrq_;
  /** 空卡槽：不挂载到任何总线。 */
  logic::hardware::StandardCartridgeSlot slot_;
  logic::hardware::CpuAddressBus cpuBus_;
  logic::hardware::PpuAddressBus ppuBus_;

  logic::hardware::RamBlock ram_;
  logic::hardware::MirroredRam ramDevice_;
  logic::hardware::Apu2a03 apu_;
  logic::hardware::Ppu2c02 ppu_;
  logic::hardware::Dma2a03 dma_;
  logic::hardware::Pad2a03 pad_;
  /** 磁带机：独立于主机的设备；主机通电时才绑定自己的调度器。 */
  std::shared_ptr<logic::hardware::TapeDeck> tapeDeck_;
  /** 软驱 A：独立于主机的设备；只有 pec9588 接上它（hasFloppy_）。 */
  std::shared_ptr<logic::hardware::StandardFloppyDrive> floppy_;
  bool hasFloppy_;
  /** 5.25 英寸软驱控制器；pec586 里没有接到总线上。 */
  logic::hardware::Disk2 disk2_;
  /** $4016-$4017：手柄口与 APU 帧计数器共用，写入同时转给两边。 */
  PadApuPort padApuPort_;
  logic::hardware::KeyboardPyramid keyboard_;
  /** 键盘的信号线：写 $4016 整个字节给键盘，读 $4017 的位 1 是键状态。 */
  hardware::KeyboardLines<logic::hardware::KeyboardPyramid> keyboardLines_;
  /** 打印机就绪线。 */
  PrinterReadyLine printerReadyLine_;
  Pec9388KeyLines key9388Lines_;
  TapeLine4016 tapeLine4016_;
  /** $4016-$4017：手柄口与 APU 帧计数器之上接键盘与打印机就绪线，按线或合并。 */
  hardware::InputPort inputPort_;
  std::array<logic::hardware::Joypad, logic::hardware::Pad2a03::PORT_COUNT> joypads_;
  /** 虚拟针式打印机；没有输出方时为空。 */
  std::unique_ptr<logic::hardware::PrinterEscp> printer_;
  PyramidBoard board_;
  logic::hardware::Cpu6502 cpu_;
  /** 断点、记录、代码数据标记与反汇编。 */
  CpuDebugKit debug_;

  /** 端口现在接着的设备：手柄口接手柄，并口接打印机。 */
  hardware::PortDevices ports_;
  bool poweredOn_{false};
};

}  /* namespace ember::bootstrap */
