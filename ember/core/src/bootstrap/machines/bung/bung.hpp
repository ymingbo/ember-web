/*
 * ------------------------------------------------------------------------
 * 名称：bung.hpp
 * 说明：主机型号 bung（邦谷 Dr.PC Jr. 学习机，Dendy 制式）的装配：2A03 的 CPU 与 APU、
 *       2C02 的 PPU、精灵 DMA、手柄口 1 与 2、AT 键盘、鼠标、软驱控制器、语音芯片与主板。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：时钟：主时钟 26,601,712 Hz，CPU 15 分频（约 1.7734 MHz），
 *       PPU 5 分频（每个 CPU 周期 3 个点），每行 341 点、每帧 312 行、
 *       vblank 从第 291 行起（50 Hz）；APU 用 NTSC 的周期表；
 *       CPU 总线与 PPU 总线的译码见 bung.cpp 与 bung-board.hpp；
 *       整机机型没有卡带，Machine 契约要求的卡槽是一个空的、不挂载的卡槽；
 *       软驱控制器的中断不接 CPU，程序靠查询状态得知；语音芯片的输出按主时钟时间混进 APU 的声音；
 *       没有磁带接口；并口接一台虚拟针式打印机（有输出方时）；
 *       手柄口 2 的数据线在读 $4016 的位 1（BIOS 的双口读取例程：锁存后每次读 $4016，
 *       位 0 移进手柄 1、位 1 移进手柄 2）；具体实现只在这里创建并连线，模块之间不互相引用。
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

#include "bootstrap/hardware/fdc-unit.hpp"
#include "bootstrap/hardware/input-port.hpp"
#include "bootstrap/hardware/mouse-motion.hpp"
#include "bootstrap/hardware/port-devices.hpp"
#include "bootstrap/machines/bung/bung-board.hpp"
#include "bootstrap/hardware/debug/cpu-debug-kit.hpp"
#include "bootstrap/machines/common/pad-apu-port.hpp"
#include "bootstrap/hardware/speech-unit.hpp"
#include "contracts/hardware/floppy-activity.hpp"
#include "contracts/hardware/interrupt-sink.hpp"
#include "contracts/hardware/machine.hpp"
#include "logic/hardware/apu-2a03/apu-2a03.hpp"
#include "logic/hardware/bus/mapped-bus.hpp"
#include "logic/hardware/cartridge-slot/standard-cartridge-slot.hpp"
#include "logic/hardware/cpu-6502/cpu-6502.hpp"
#include "logic/hardware/dma-2a03/dma-2a03.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/joypad/joypad.hpp"
#include "logic/hardware/keyboard-bung/keyboard-bung.hpp"
#include "logic/hardware/lines/line-output.hpp"
#include "logic/hardware/lines/wired-or-line.hpp"
#include "logic/hardware/mapper-chips/mmc1/mmc1.hpp"
#include "logic/hardware/mapper-chips/mmc2/mmc2.hpp"
#include "logic/hardware/mapper-chips/mmc3/mmc3.hpp"
#include "logic/hardware/mouse-bung/mouse-bung.hpp"
#include "logic/hardware/pad-2a03/pad-2a03.hpp"
#include "logic/hardware/ppu-2c02/ppu-2c02.hpp"
#include "logic/hardware/printer-escp/printer-escp.hpp"
#include "logic/hardware/ram/ram-block.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/speech-lpc/speech-lpc.hpp"

namespace ember::bootstrap {

/** 邦谷学习机（Dendy 制式）。 */
class BungMachine final : public contracts::hardware::Machine, private contracts::hardware::MachineDebugger {
 public:
  /** 主时钟频率（赫兹）：Dendy 制式；软盘游戏换成 NTSC 后 CPU 为 1789772.5 赫兹，分频比不变。 */
  static constexpr double MASTER_CLOCK_HZ = 26'601'712.0;
  static constexpr double NTSC_MASTER_CLOCK_HZ = 1'789'772.5 * 15.0;
  /** 每个 CPU 周期的主时钟周期数。 */
  static constexpr contracts::hardware::MasterTime CPU_TICKS_PER_CYCLE = 15;
  /** 每个 PPU 点的主时钟周期数。 */
  static constexpr contracts::hardware::MasterTime PPU_TICKS_PER_DOT = 5;
  /** 每帧的行数与 vblank 起始行（Dendy 与 NTSC）。 */
  static constexpr int SCANLINES_PER_FRAME = 312;
  static constexpr int VBLANK_LINE = 291;
  static constexpr int NTSC_SCANLINES_PER_FRAME = 262;
  static constexpr int NTSC_VBLANK_LINE = 241;

  /**
   * @param bios BIOS ROM 的内容，大小必须是 32KB（邦谷博士 PC Jr.）或 128KB（KW2000、KW3000），不含 iNES 文件头。
   * @param floppyActivity 软驱马达开关变化时通知它，必须活到主机销毁；为空时不通知。
   * @param floppyDrive 软驱 A：独立于主机的设备，由外面创建并在多台主机之间共用，
   *   主机创建时接入、销毁时解除，盘片留在里面；为空时主机自己带一个（测试用）。
   * @param printerOutput 打印机输出的页交给它，必须活到主机销毁；为空时并口不接打印机。
   * @throws shared::CoreError hardware.invalidArgument：BIOS 大小不对。
   */
  explicit BungMachine(std::vector<std::uint8_t> bios, contracts::hardware::FloppyActivity* floppyActivity = nullptr,
                       std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive = nullptr, contracts::hardware::PrinterOutput* printerOutput = nullptr);
  ~BungMachine() override;

  BungMachine(const BungMachine&) = delete;
  BungMachine& operator=(const BungMachine&) = delete;

  void powerOn() override;
  void powerOff() override;
  void softReset() override;
  [[nodiscard]] bool isPoweredOn() const override { return poweredOn_; }
  void run(contracts::hardware::MasterTime ticks) override;
  void runFrame() override;
  [[nodiscard]] contracts::hardware::FrameBuffer frame() const override { return ppu_.frame(); }
  [[nodiscard]] double framesPerSecond() const override {
    return (ntsc_ ? NTSC_MASTER_CLOCK_HZ : MASTER_CLOCK_HZ) / (static_cast<double>(PPU_TICKS_PER_DOT) * 341.0 * (ntsc_ ? NTSC_SCANLINES_PER_FRAME : dendyScanlines()));
  }
  [[nodiscard]] std::optional<contracts::hardware::Region> fixedRegion() const override { return ntsc_ ? contracts::hardware::Region::Ntsc : contracts::hardware::Region::Dendy; }
  [[nodiscard]] unsigned audioSampleRate() const override { return logic::hardware::Apu2a03::SAMPLE_RATE; }
  void takeAudio(std::vector<float>& samples) override;
  void setButtons(unsigned port, std::uint8_t buttons) override;
  void setPortDevice(std::string_view port, std::string_view device) override;
  [[nodiscard]] unsigned padPortCount() const override { return static_cast<unsigned>(joypads_.size()); }
  void input(const contracts::hardware::InputEvent& event) override;
  /** 邦谷的键盘属于机器。 */
  [[nodiscard]] bool keyboardIsMachineInput() const override { return true; }
  /** 邦谷带鼠标。 */
  [[nodiscard]] bool hasMouse() const override { return true; }
  [[nodiscard]] contracts::hardware::CpuRegisters cpuRegisters() const override { return cpu_.registers(); }
  [[nodiscard]] const contracts::hardware::Clock& clock() const override { return scheduler_; }
  contracts::hardware::CartridgeSlot& cartridgeSlot() override { return slot_; }
  contracts::hardware::IrqOutput& cartridgeIrq() override { return cartridgeIrq_; }
  contracts::hardware::MachineDebugger* debugger() override { return this; }
  [[nodiscard]] unsigned floppyDriveCount() const override { return 1; }
  contracts::hardware::FloppyDrive* floppyDrive(unsigned index) override { return index == 0 ? floppy_.get() : nullptr; }
  [[nodiscard]] bool supportsState() const override { return true; }
  void releaseKeys() override {
    for (unsigned code = 0; code < 256; ++code) keyboard_.setKey(static_cast<std::uint8_t>(code), false);
  }
  [[nodiscard]] std::vector<std::uint8_t> saveState() const override;
  void loadState(std::span<const std::uint8_t> state) override;
  contracts::hardware::PrinterControl* printer() override { return printer_.get(); }

  /* 测试与调试用 */
  [[nodiscard]] logic::hardware::Ppu2c02& ppu() { return ppu_; }
  [[nodiscard]] const logic::hardware::Ppu2c02& ppu() const { return ppu_; }
  [[nodiscard]] logic::hardware::Apu2a03& apu() { return apu_; }
  [[nodiscard]] BungBoard& board() { return board_; }
  [[nodiscard]] const BungBoard& board() const { return board_; }
  [[nodiscard]] logic::hardware::KeyboardBung& keyboard() { return keyboard_; }
  [[nodiscard]] logic::hardware::MouseBung& mouse() { return mouse_; }
  [[nodiscard]] logic::hardware::SpeechLpc& speech() { return speech_.chip(); }
  /** 现在是不是 NTSC 制式。 */
  [[nodiscard]] bool ntsc() const { return ntsc_; }
  [[nodiscard]] logic::hardware::FdcUpd765& fdc() { return fdc_.controller(); }
  /** 2K 内部 RAM。 */
  [[nodiscard]] const contracts::hardware::StorageRegion& internalRam() const { return ram_; }
  /** 不经 CPU 读 CPU 总线，读不改变状态。 */
  std::uint8_t peekCpuBus(std::uint16_t address) { return cpuBus_.peek(address); }

 private:
  /** 软驱控制器的中断不接 CPU：程序查询状态位。 */
  class IgnoredInterrupts final : public contracts::hardware::InterruptSink {
   public:
    void raise(std::uint8_t /*sourceMask*/) override {}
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

  /**
   * 手柄口 2 的数据线：读 $4016 的位 1，每读一次移出一位；写 $4016 的位 0 是锁存线。
   * 手柄 2 不插在 $4017 上，所以不在 Pad2a03 的口 2 里，由这里直接驱动。
   */
  class Pad2Line final : public contracts::hardware::InputPortDevice {
   public:
    explicit Pad2Line(logic::hardware::Joypad& joypad) : joypad_(joypad) {}
    void write(std::uint16_t address, std::uint8_t value) override {
      if (address == hardware::PORT_4016_ADDRESS) joypad_.setLatch((value & 0x01U) != 0);
    }
    contracts::hardware::BusRead read(std::uint16_t address) override {
      if (address != hardware::PORT_4016_ADDRESS) return contracts::hardware::releaseBus();
      return contracts::hardware::driveBus(static_cast<std::uint8_t>(joypad_.clockData() << 1), 0x02);
    }

   private:
    logic::hardware::Joypad& joypad_;
  };

  /** 把鼠标事件换算成鼠标的位移与按键。 */
  void applyMouse(const contracts::hardware::MouseInput& mouse);
  /** 把制式换成 NTSC（true）或 Dendy（false）：PPU 的帧长下一帧生效，APU 的 CPU 频率马上改。 */
  void setVideoMode(bool ntsc);
  /** Dendy 制式每帧的行数与 vblank 起始行：KW2000、KW3000 是 310 行、第 289 行。 */
  [[nodiscard]] int dendyScanlines() const { return board_.bios() == BungBoard::Bios::Standard ? SCANLINES_PER_FRAME : BungBoard::KW_LINES_PER_FRAME; }
  [[nodiscard]] int dendyVblankLine() const { return board_.bios() == BungBoard::Bios::Standard ? VBLANK_LINE : BungBoard::KW_VBLANK_LINE; }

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
  std::array<logic::hardware::Joypad, logic::hardware::Pad2a03::PORT_COUNT> joypads_;
  PadApuPort padApuPort_;
  /** 手柄口 2 的数据线（读 $4016 位 1）。 */
  Pad2Line pad2Line_;
  /** $4016-$4017：手柄口 1 经 PadApuPort，手柄口 2 的数据线叠在 $4016 的位 1 上。 */
  hardware::InputPort inputPort_;
  logic::hardware::KeyboardBung keyboard_;
  logic::hardware::MouseBung mouse_;
  IgnoredInterrupts ignoredInterrupts_;
  std::shared_ptr<logic::hardware::StandardFloppyDrive> floppy_;
  hardware::FdcUnit fdc_;
  hardware::SpeechUnit speech_;
  /** 软盘游戏里模拟的三个 mapper 芯片。 */
  logic::hardware::mapper_chips::Mmc1 mmc1_;
  logic::hardware::mapper_chips::Mmc2 mmc2_;
  logic::hardware::mapper_chips::Mmc3 mmc3_;
  /** 并口打印机（有输出口时才有），必须在主板之前创建。 */
  std::unique_ptr<logic::hardware::PrinterEscp> printer_;
  BungBoard board_;
  logic::hardware::Cpu6502 cpu_;
  /** 断点、记录、代码数据标记与反汇编。 */
  CpuDebugKit debug_;

  /** 鼠标事件到整数位移的换算（留着凑不够 1 个单位的小数）。 */
  hardware::MouseMotion mouseMotion_;
  /** 现在是不是 NTSC 制式（软盘游戏开始运行后；复位回到 Dendy）。 */
  bool ntsc_{false};
  /** 端口现在接着的设备：两个手柄口接手柄，并口接打印机。 */
  hardware::PortDevices ports_;
  bool poweredOn_{false};
};

}  /* namespace ember::bootstrap */
