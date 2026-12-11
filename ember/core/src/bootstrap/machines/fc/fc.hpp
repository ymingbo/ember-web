/*
 * ------------------------------------------------------------------------
 * 名称：fc.hpp
 * 说明：主机型号 fc（经典 FC）的装配：2K 内部 RAM、2C02 PPU、2A03 APU、精灵 DMA、手柄口、卡槽、
 *       2K 名称表显存，以及制式（NTSC、PAL 或 Dendy，构造时给出）
 *       与卡带声明的设备（输入口设备、卡带地址范围内的设备、打印机）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：时钟按制式不同（见 Timing）：NTSC 主时钟 21.477272 MHz，
 *       CPU 12 分频、PPU 4 分频，每帧 262 行；
 *       PAL 主时钟 26.601712 MHz，CPU 16 分频、PPU 5 分频，
 *       每帧 312 行、vblank 从第 241 行起，APU 用 PAL 周期表；
 *       Dendy 主时钟同 PAL，CPU 15 分频（约 1.7734 MHz）、PPU 5 分频，
 *       vblank 从第 291 行起，APU 用 NTSC 周期表；
 *       CPU 总线与 PPU 总线的译码见 fc.cpp；具体实现只在这里创建并连线，模块之间不互相引用。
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
#include "bootstrap/hardware/ports/keyboard-lines.hpp"
#include "bootstrap/hardware/ports/tape-port.hpp"
#include "bootstrap/hardware/debug/cpu-debug-kit.hpp"
#include "bootstrap/machines/common/floppy-bay.hpp"
#include "bootstrap/machines/common/pad-apu-port.hpp"
#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"
#include "contracts/hardware/machine.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "logic/hardware/apu-2a03/apu-2a03.hpp"
#include "logic/hardware/bus/mapped-bus.hpp"
#include "logic/hardware/cartridge-slot/standard-cartridge-slot.hpp"
#include "logic/hardware/cpu-6502/cpu-6502.hpp"
#include "logic/hardware/dma-2a03/dma-2a03.hpp"
#include "logic/hardware/joypad/joypad.hpp"
#include "logic/hardware/keyboard-fc/keyboard-fc.hpp"
#include "logic/hardware/lines/line-output.hpp"
#include "logic/hardware/lines/wired-or-line.hpp"
#include "logic/hardware/nametable-ram/nametable-ram.hpp"
#include "logic/hardware/pad-2a03/pad-2a03.hpp"
#include "logic/hardware/ppu-2c02/ppu-2c02.hpp"
#include "logic/hardware/printer-escp/printer-escp.hpp"
#include "logic/hardware/ram/ram-block.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/tape-deck/tape-deck.hpp"

namespace ember::bootstrap {

/** 经典 FC。 */
class FcMachine final : public contracts::hardware::Machine, private contracts::hardware::MachineDebugger {
 public:
  /** 一种制式的时钟与扫描参数。 */
  struct Timing {
    /** 主时钟频率（赫兹）。 */
    double masterClockHz;
    /** 每个 CPU 周期的主时钟周期数。 */
    contracts::hardware::MasterTime cpuTicksPerCycle;
    /** 每个 PPU 点的主时钟周期数。 */
    contracts::hardware::MasterTime ppuTicksPerDot;
    /** 每帧的行数。 */
    int frameLines;
    /** vblank 置位的行。 */
    int vblankLine;
    /** 开启背景的奇数帧是否少一个点。 */
    bool oddFrameSkip;
  };
  /** NTSC：任天堂 NTSC 红白机。 */
  static constexpr Timing NTSC_TIMING{21'477'272.0, 12, 4, 262, 241, true};
  /** PAL：任天堂 PAL 红白机，CPU 约 1.6626 MHz。 */
  static constexpr Timing PAL_TIMING{26'601'712.0, 16, 5, 312, 241, false};
  /** Dendy 时序（国产 50 Hz 机型与学习机）：CPU 约 1.7734 MHz；卡带声明了每帧的行数时，vblank 起始行是行数减 21。 */
  static constexpr Timing DENDY_TIMING{26'601'712.0, 15, 5, 312, 291, false};
  static constexpr int DENDY_VBLANK_LINES_BEFORE_END = 21;
  /**
   * 上电后 PPU 第 0 点相对时间 0 的延迟（主时钟周期数），
   * 决定 CPU 与 PPU 的相位，按 blargg 的 PPU 时序测试调定。
   */
  static constexpr contracts::hardware::MasterTime PPU_PHASE_TICKS = 1;

  /**
   * @param tapeDeck 磁带机：独立于主机的设备，由外面创建并在多台主机之间共用，
   *   主机通电时接上它；为空时主机自己带一台（测试用）。
   * @param devices 设备目录：
   *   应用卡带声明的硬件时按它创建输入口设备与卡带地址范围内的设备；为空时不支持这些声明。
   * @param floppyDrive 软驱 A：独立于主机的设备，卡带声明了软驱控制器时接入；为空时主机没有软驱。
   * @param floppyActivity 软驱马达开关变化时通知它，必须活到主机销毁；为空时不通知。
   * @param printerOutput 卡带声明的打印机把输出的页交给它，必须活到主机销毁；为空时主机不接打印机。
   * @param region 制式：分频、主时钟与 APU 的周期表都按它定，只能在构造时给出；
   *   卡带声明的制式必须与它一致（NTSC 除外，默认值）。
   */
  explicit FcMachine(std::shared_ptr<logic::hardware::TapeDeck> tapeDeck = nullptr, std::shared_ptr<const contracts::hardware::HardwareCatalog> devices = nullptr,
                     std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive = nullptr, contracts::hardware::FloppyActivity* floppyActivity = nullptr,
                     contracts::hardware::PrinterOutput* printerOutput = nullptr, contracts::hardware::Region region = contracts::hardware::Region::Ntsc);
  ~FcMachine() override;

  FcMachine(const FcMachine&) = delete;
  FcMachine& operator=(const FcMachine&) = delete;

  void powerOn() override;
  void powerOff() override;
  void softReset() override;
  [[nodiscard]] bool isPoweredOn() const override { return poweredOn_; }
  void run(contracts::hardware::MasterTime ticks) override;
  void runFrame() override;
  [[nodiscard]] contracts::hardware::FrameBuffer frame() const override { return ppu_.frame(); }
  /**
   * NTSC：每帧 262 行，开启背景的奇数帧少一个点，平均每帧 89341.5 个点；
   * PAL：每帧 312 行，没有跳点；Dendy：每帧 312 行（可加到 313 行），没有跳点。
   */
  [[nodiscard]] double framesPerSecond() const override { return masterClockHz_ / (static_cast<double>(timing_.ppuTicksPerDot) * (341.0 * frameLines_ - (oddFrameSkip_ ? 0.5 : 0.0))); }
  [[nodiscard]] unsigned audioSampleRate() const override { return logic::hardware::Apu2a03::SAMPLE_RATE; }
  void takeAudio(std::vector<float>& samples) override;
  void setButtons(unsigned port, std::uint8_t buttons) override;
  [[nodiscard]] unsigned padPortCount() const override { return static_cast<unsigned>(joypads_.size()); }
  void input(const contracts::hardware::InputEvent& event) override;
  [[nodiscard]] contracts::hardware::CpuRegisters cpuRegisters() const override { return cpu_.registers(); }
  [[nodiscard]] const contracts::hardware::Clock& clock() const override { return scheduler_; }
  contracts::hardware::CartridgeSlot& cartridgeSlot() override { return slot_; }
  contracts::hardware::IrqOutput& cartridgeIrq() override { return cartridgeIrq_; }
  contracts::hardware::MachineDebugger* debugger() override { return this; }
  contracts::hardware::TapeControl* tape() override { return tapeDeck_.get(); }
  contracts::hardware::TapeLine* tapeLine() override { return tapeDeck_.get(); }
  contracts::hardware::Scheduler* cartridgeScheduler() override { return &scheduler_; }
  [[nodiscard]] contracts::hardware::ClockDomain cartridgeCpuClock() const override { return contracts::hardware::ClockDomain{timing_.cpuTicksPerCycle}; }
  void connectFamilyKeyboard(bool connected) override;
  /** 接上 Family BASIC 键盘或卡带声明了键盘时，键盘属于机器；否则经典 FC 没有键盘。 */
  [[nodiscard]] bool keyboardIsMachineInput() const override { return familyKeyboardConnected_ || declaredKeyboard_; }
  /** 卡带声明了鼠标时主机带鼠标。 */
  [[nodiscard]] bool hasMouse() const override { return declaredMouse_; }
  [[nodiscard]] std::vector<contracts::hardware::PadOccupancy> padOccupancies() const override { return inputPort_.occupancies(); }
  /** 卡带声明的设备用到的打印机的控制；没有声明这类设备时为空。 */
  contracts::hardware::PrinterControl* printer() override;
  void applyCartridgeHardware(const contracts::hardware::CartridgeHardware& hardware) override;
  [[nodiscard]] contracts::hardware::CartridgeDevice* cartridgeDevice(std::string_view id) override;
  [[nodiscard]] bool supportsState() const override { return true; }
  void releaseKeys() override {
    keyboard_.releaseAll();
    for (const auto& device : portDevices_) device->releaseAll();
    for (const auto& device : busDevices_) device->releaseAll();
  }
  [[nodiscard]] std::vector<std::uint8_t> saveState() const override;
  void loadState(std::span<const std::uint8_t> state) override;

  /* 测试与调试用 */
  [[nodiscard]] logic::hardware::Ppu2c02& ppu() { return ppu_; }
  [[nodiscard]] const logic::hardware::Ppu2c02& ppu() const { return ppu_; }
  [[nodiscard]] logic::hardware::Apu2a03& apu() { return apu_; }
  [[nodiscard]] const logic::hardware::Apu2a03& apu() const { return apu_; }
  /** 2K 内部 RAM。 */
  [[nodiscard]] const contracts::hardware::StorageRegion& internalRam() const { return ram_; }
  /** 主板上的名称表显存（2K）。 */
  [[nodiscard]] const logic::hardware::NametableRam& nametableRam() const { return nametableRam_; }
  /** 不经 CPU 直接读 PPU 总线（图案表与名称表，不含调色板），读不改变 PPU 的状态。 */
  std::uint8_t peekPpuBus(std::uint16_t address) { return ppuBus_.read(address); }

 private:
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

  /** 按磁带、Family BASIC 键盘（接上时）、卡带声明的输入口设备的顺序重新接好输入口。 */
  void connectInputLayers();

  /** 卡带声明了 Dendy 每帧的行数时，改每帧的行数与 vblank 起始行（行数减 21）。 */
  void setDendyFrameLines(int lines);

  /** 各制式的时钟与扫描参数。 */
  static const Timing& timingFor(contracts::hardware::Region region);

  /** 构造时的制式：它决定时钟、分频与 APU 用哪张周期表，必须声明在这些部件之前。 */
  const contracts::hardware::Region region_;
  /** 构造时制式的时钟与扫描参数。 */
  const Timing timing_;

  logic::hardware::MasterScheduler scheduler_;
  logic::hardware::WiredOrIrqLine irq_;
  logic::hardware::WiredOrIrqLine nmi_;
  logic::hardware::WiredOrRdyLine rdy_;
  /** 卡槽的 IRQ 引脚，在 IRQ 线上占一个固定来源。 */
  logic::hardware::LineIrqOutput cartridgeIrq_;
  logic::hardware::CpuAddressBus cpuBus_;
  logic::hardware::PpuAddressBus ppuBus_;

  logic::hardware::RamBlock ram_;
  logic::hardware::MirroredRam ramDevice_;
  logic::hardware::StandardCartridgeSlot slot_;
  logic::hardware::NametableRam nametableRam_;
  logic::hardware::Apu2a03 apu_;
  logic::hardware::Ppu2c02 ppu_;
  logic::hardware::Dma2a03 dma_;
  logic::hardware::Pad2a03 pad_;
  /** Family BASIC 数据录音机与声像磁带：磁带机，信号线接在 $4016；主机通电时才绑定自己的调度器。 */
  std::shared_ptr<logic::hardware::TapeDeck> tapeDeck_;
  /** $4016-$4017：手柄口与 APU 帧计数器共用，写入同时转给两边。 */
  PadApuPort padApuPort_;
  /** Family BASIC 键盘（接在扩展口上，默认没接）。 */
  logic::hardware::KeyboardFc keyboard_;
  /** 磁带机的信号线（读回受写 $4016 的位 2 控制）。 */
  hardware::TapePort tapePort_;
  /** Family BASIC 键盘的信号线，接上键盘时才接到输入口。 */
  hardware::KeyboardLines<logic::hardware::KeyboardFc> familyKeyboardLines_;
  /** Family BASIC 键盘接上了。 */
  bool familyKeyboardConnected_{false};
  /** $4016-$4017：手柄口与 APU 帧计数器之上接磁带、键盘与卡带声明的输入口设备。 */
  hardware::InputPort inputPort_;
  std::array<logic::hardware::Joypad, logic::hardware::Pad2a03::PORT_COUNT> joypads_;
  logic::hardware::Cpu6502 cpu_;
  /** 断点、记录、代码数据标记与反汇编。 */
  CpuDebugKit debug_;

  bool poweredOn_{false};

  /**
   * 当前的主时钟、每帧行数与奇数帧是否少一个点：构造时取制式的值，
   * 卡带声明了 Dendy 每帧的行数时在 applyCartridgeHardware 里改行数。
   */
  double masterClockHz_{timing_.masterClockHz};
  int frameLines_{timing_.frameLines};
  bool oddFrameSkip_{timing_.oddFrameSkip};

  /**
   * 卡带声明的设备：软驱接入口、设备目录、输入口设备、卡带地址范围内的设备、
   * 按标识查找的表。设备按调度器登记事件，声明在所有部件之后，所以最先销毁。
   */
  std::unique_ptr<StandardFloppyBay> floppyBay_;
  std::shared_ptr<const contracts::hardware::HardwareCatalog> deviceCatalog_;
  /** 打印机输出的页交给它；为空时主机不接打印机。 */
  contracts::hardware::PrinterOutput* printerOutput_{nullptr};
  /**
   * 声明了用到打印机的设备且有打印输出方时创建的打印机，
   * 设备经并口使用它；打印机按调度器登记超时，所以比设备晚销毁。
   */
  std::unique_ptr<logic::hardware::PrinterEscp> printer_;
  /** 没有打印机时设备拿到的空并口。 */
  contracts::hardware::NullParallelPort noPrinter_;
  /** 卡带声明了键盘、鼠标（按设备目录给出的特性）。 */
  bool declaredKeyboard_{false};
  bool declaredMouse_{false};
  std::vector<std::unique_ptr<contracts::hardware::PortDevice>> portDevices_;
  std::vector<std::unique_ptr<contracts::hardware::CartridgeDevice>> busDevices_;
  std::vector<std::pair<std::string, contracts::hardware::CartridgeDevice*>> deviceIds_;
};

}  /* namespace ember::bootstrap */
