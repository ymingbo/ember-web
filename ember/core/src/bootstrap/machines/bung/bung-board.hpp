/*
 * ------------------------------------------------------------------------
 * 名称：bung-board.hpp
 * 说明：主机型号 bung（邦谷 Dr.PC Jr. 学习机）主板上的存储与整机寄存器：BIOS ROM、
 *       程序 RAM、游戏程序 RAM、存档 RAM、字符 RAM、名称表显存，$4180-$41BF 的整机寄存器、
 *       周期计数 IRQ、BIOS 装载模式、系统模式与游戏模式、背景图案的外部锁存。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：这些是主机型号自己的胶合逻辑（不属于任何芯片模块），只由 bung.cpp 创建并挂到总线上；
 *       行为按 BIOS 与软盘游戏对它的实际用法定，没有经过真机核对；
 *       存储：BIOS ROM 32KB（4K 一页，装载模式里可以单独换进 $E000）；
 *       程序 RAM 512KB（装载模式与系统模式用，分 4K、8K、16K、
 *       32K 的页）；游戏程序 RAM 1MB（软盘游戏开始运行时把程序 RAM 复制进来，
 *       游戏的页寄存器与 mapper 芯片选它的 8K 页）；
 *         存档 RAM 32KB（8K 一页接到 $6000）；字符 RAM 512KB（按 1K 页接到图案区，
 *         也可以接到名称表）；小字符 RAM 32KB（只给没有字符数据的 mapper 游戏）；
 *         $4000-$5FFF 里没有别的用途的地址是 8K 的主板 RAM；
 *         名称表显存 4K（四个 1K 页，常用的连接方式只用其中两个）；外部锁存的每图块字符页表 4K；
 *       装载模式（上电后）：$E000-$EFFF 是 BIOS 的第 $4180 位 2-0 页（4K），
 *       $F000-$FFFF 是 BIOS 的最后一页（$41AF 位 1-0 选 BIOS 组，
 *       只有第 0 组有内容，其余组读出 0）；
 *       $8000-$DFFF 读程序 RAM 的 32K 一组（读组取自 $4190，写组取自 $4191）的前 24K，
 *         $6000-$7FFF 读这一组的后 8K，
 *         $4180 位 7 为 1 时 $6000-$7FFF 换成存档 RAM 的 8K 页（页号取自 $41AF 位 1-0）；
 *         写 $E000 以上的地址无效；
 *       离开装载模式：写 $42FC-$42FF（交出机器）；
 *       之后 $6000-$7FFF 一律是存档 RAM，$8000-$FFFF 按 $4181 位 5-4 的机器模式：
 *         0 游戏：$8000-$FFFF 是 4 个 8K 窗口（上电时是 BIOS 的 4 页，
 *         游戏开始后是游戏程序 RAM 的页），写入是游戏自己板子的页寄存器；
 *         1 系统：程序 RAM 的窗口，页宽由 $4181 位 3-2 选（8K、16K、
 *         32K），页号取自 $4190-$4193 并按 $4183 位 7-4 取低位；
 *         2、3 软盘游戏用 MMC1、MMC3：窗口同游戏，写入交给对应的 mapper 芯片；
 *       寄存器（$4180-$41BF 原样保存，下面是已经用到的）：$4180 位 7 存档 RAM、
 *       位 2-0 BIOS 页；$4181 位 1-0 字符页宽度（1K、2K、4K、8K）、
 *       位 3-2 程序页宽度、位 5-4 机器模式、位 6 自带游戏、位 7 MMC2 模式；
 *         $4182 位 1-0 计数器的模式、位 6-4 名称表连接方式；
 *         $4183 位 7-4 程序页号掩码、位 3-0 字符页号掩码；$4188、$4189、
 *         $418B 软驱控制器的主状态/数据率、数据、DOR；写数据寄存器时若 DOR 位 2 为 0 就先放开复位；
 *         $418E、$418F 键盘接口与中断状态；
 *         $4190-$4193 程序 RAM 页；$4194、$4195 名称表字符页；
 *         $4198-$419F 字符页；$41A1、$41A2 周期计数器；$41A3 计数器的允许位；
 *         $41A4 名称表连接；$41AC 语音；$41AF 位 1-0 BIOS 组；
 *         写入时有动作的地址之外，$4100-$5FFF 的读写落在主板 RAM 里；
 *       周期计数器：$4182 位 1-0 为 2 时向上数到 $FFFF，为 3 时向下数到 0，其余模式不走，
 *       数到头发一次 IRQ 并关掉允许位，$41A3 位 0 允许并撤销请求；
 *       外部锁存：$418D 位 1 为 1 时背景图块的图案按这张表读，而不是按图案区的映射：
 *       每次写名称表同时把当时的 $4194 记进每图块字符页表；位 0 也为 1 时背景用 1 位字形；
 *       鼠标：每帧在系统模式里把鼠标的 3 字节报告放进系统程序读的变量 $FFAB-$FFAD；
 *       帧时钟：每帧在可见画面结束的那一行触发一次：键盘检测按键、检查软盘、处理鼠标；
 *       KW2000、KW3000 是同一块主板换了 128KB 的 BIOS（四组 32K，$41AF 位 1-0 选组）：
 *         KW2000 写 $41A5 离开装载模式；KW3000 的装载模式把窗口分成三段（$E000 起是 BIOS 的前 8K、
 *         $C000-$DFFF 是 $41B4 位 3-0 选的 8K BIOS 页、$8000-$BFFF 是 $4190 选的 16K 程序 RAM），
 *         $6000-$7FFF 始终是 $41B4 位 7 打开、$41B7 选页的存档 RAM，$41B5 位 5 就是装载模式本身；
 *         两者的帧都是 310 行、vblank 从第 289 行起；光盘机只做“有光盘机、仓是空的”：$41AE 是数据口，
 *         $41AF 位 7 为 1 表示有应答字节等着读、位 6 是忙（总是不忙）；
 *         软复位按“整机状态回到上电值、各块 RAM 保持”处理。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "bootstrap/hardware/voice-mixer.hpp"
#include "bootstrap/machines/common/fdc-port-bridge.hpp"
#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/floppy-drive.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/irq-line.hpp"
#include "contracts/hardware/mapper-circuit.hpp"
#include "contracts/hardware/scheduler.hpp"
#include "logic/hardware/fdc-upd765/fdc-upd765.hpp"
#include "logic/hardware/keyboard-bung/keyboard-bung.hpp"
#include "logic/hardware/mapper-chips/mmc1/mmc1.hpp"
#include "logic/hardware/mouse-bung/mouse-bung.hpp"
#include "logic/hardware/ppu-2c02/ppu-2c02.hpp"
#include "logic/hardware/speech-lpc/speech-lpc.hpp"

namespace ember::bootstrap {

/** 邦谷主板。 */
class BungBoard final : public contracts::hardware::EventListener {
 public:
  /** BIOS ROM 的容量（字节）：邦谷博士 PC Jr. 的 32K。 */
  static constexpr std::size_t ROM_SIZE = 32 * 1024;
  /** KW2000、KW3000 的 BIOS ROM 容量：四组 32K。 */
  static constexpr std::size_t KW_ROM_SIZE = 128 * 1024;
  /** BIOS 的种类：邦谷博士 PC Jr.（V1.0a、V1.5a）、KW2000、KW3000。 */
  enum class Bios : std::uint8_t { Standard, Kw2000, Kw3000 };
  /** KW 机型每帧的行数与 vblank 起始行（Dendy 制式）。 */
  static constexpr int KW_LINES_PER_FRAME = 310;
  static constexpr int KW_VBLANK_LINE = 289;
  /** KW3000 读键盘时钟的循环更慢，键盘的半个时钟周期要加倍。 */
  static constexpr unsigned KW3000_KEYBOARD_HALF_PERIOD = 128;
  /** 装载模式与系统模式用的程序 RAM。 */
  static constexpr std::size_t PROGRAM_RAM_SIZE = 512 * 1024;
  /** 软盘游戏运行时用的程序 RAM。 */
  static constexpr std::size_t GAME_RAM_SIZE = 1024 * 1024;
  /** 存档 RAM。 */
  static constexpr std::size_t SAVE_RAM_SIZE = 32 * 1024;
  /** 字符 RAM 与只给没有字符数据的游戏用的小字符 RAM。 */
  static constexpr std::size_t CHARACTER_RAM_SIZE = 512 * 1024;
  static constexpr std::size_t SMALL_CHARACTER_RAM_SIZE = 32 * 1024;
  /** $4000-$5FFF 的主板 RAM。 */
  static constexpr std::size_t BOARD_RAM_SIZE = 8 * 1024;
  /** 名称表显存与每图块字符页表的容量。 */
  static constexpr std::size_t NAMETABLE_SIZE = 4 * 1024;
  static constexpr std::size_t TILE_BANK_TABLE_SIZE = 4 * 1024;
  /** 整机寄存器的个数（$4180-$41BF）。 */
  static constexpr std::size_t REGISTER_COUNT = 0x40;
  /** 每帧的行数（Dendy 与 NTSC）与可见行数。 */
  static constexpr int LINES_PER_FRAME = 312;
  static constexpr int NTSC_LINES_PER_FRAME = 262;
  static constexpr int VISIBLE_LINES = 240;

  /** 软盘游戏用的三个 mapper 芯片。 */
  struct GameChips {
    logic::hardware::mapper_chips::Mmc1& mmc1;
    contracts::hardware::MapperCircuit& mmc2;
    contracts::hardware::MapperCircuit& mmc3;
  };

  /**
   * @param rom BIOS ROM 的内容，大小必须是 ROM_SIZE 或 KW_ROM_SIZE。
   * @param scheduler 调度器：帧时钟与周期计数靠它的事件推进。
   * @param irq IRQ 线，本板在其上登记两个来源（周期计数、键盘）。
   * @param ppu PPU：读它的 $2000 与取指位置。
   * @param fdc 软驱控制器。
   * @param drive 软驱驱动器（盘片更换线、盘片在位线、盘片内容）。
   * @param speech 语音芯片（邦谷变体）。
   * @param keyboard AT 键盘接口。
   * @param mouse 鼠标。
   * @param chips 软盘游戏用的 mapper 芯片。
   * @param printer 并口上的打印机，为空时并口没有接打印机。
   * @param readInternalRam 读 CPU 内部 RAM（$0000-$07FF）
   *   的一个字节：软盘游戏的装载程序在那里留下标记。
   * @param lineTicks 一个 PPU 行占的主时钟周期数。
   * @param cpuCycleTicks 一个 CPU 周期占的主时钟周期数。
   * @throws shared::CoreError hardware.invalidArgument：ROM 大小不对。
   */
  BungBoard(std::vector<std::uint8_t> rom, contracts::hardware::Scheduler& scheduler, contracts::hardware::IrqLine& irq, logic::hardware::Ppu2c02& ppu,
            logic::hardware::FdcUpd765& fdc, contracts::hardware::FloppyDrive& drive, logic::hardware::SpeechLpc& speech, logic::hardware::KeyboardBung& keyboard,
            logic::hardware::MouseBung& mouse, GameChips chips, contracts::hardware::ParallelPort* printer, std::function<std::uint8_t(std::uint16_t)> readInternalRam, contracts::hardware::MasterTime lineTicks,
            contracts::hardware::MasterTime cpuCycleTicks);

  BungBoard(const BungBoard&) = delete;
  BungBoard& operator=(const BungBoard&) = delete;

  /** 由 ROM 的大小与校验值认出 BIOS 的种类；128K 且不是 KW3000 的按 KW2000 处理。 */
  [[nodiscard]] static Bios identify(const std::vector<std::uint8_t>& rom);
  [[nodiscard]] Bios bios() const { return bios_; }

  /** CPU 总线上 $4100-$FFFF 的设备。 */
  contracts::hardware::BusDevice& cpuSide() { return cpuSide_; }
  /** PPU 总线上 $0000-$3EFF 的设备。 */
  contracts::hardware::BusDevice& videoSide() { return videoSide_; }
  /** CPU 总线上 $2000-$3FFF 的设备（代理 PPU 寄存器）。 */
  contracts::hardware::BusDevice& ppuPort() { return ppuPort_; }

  /** 上电：存储清零，寄存器与各计数回到初值；邦谷博士 PC Jr. 的软复位不动主板（窗口与寄存器保持原样），KW 的软复位让寄存器与映射回到上电值、各块 RAM 保持。 */
  void reset(bool power);

  /** 从现在起按 PPU 的帧节拍启动帧时钟：现在是第 0 行的第 0 点。 */
  void startFrameClock();
  /** 停止帧时钟与周期计数。 */
  void stopFrameClock();

  void onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) override;

  // 调试与测试用
  [[nodiscard]] const std::vector<std::uint8_t>& rom() const { return rom_; }
  [[nodiscard]] const std::vector<std::uint8_t>& programRam() const { return programRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& programRam() { return programRam_; }
  [[nodiscard]] const std::vector<std::uint8_t>& gameRam() const { return gameRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& gameRam() { return gameRam_; }
  [[nodiscard]] const std::vector<std::uint8_t>& saveRam() const { return saveRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& saveRam() { return saveRam_; }
  [[nodiscard]] const std::vector<std::uint8_t>& characterRam() const { return characterRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& characterRam() { return characterRam_; }
  [[nodiscard]] const std::vector<std::uint8_t>& smallCharacterRam() const { return smallCharacterRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& smallCharacterRam() { return smallCharacterRam_; }
  [[nodiscard]] const std::vector<std::uint8_t>& boardRam() const { return boardRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& boardRam() { return boardRam_; }
  [[nodiscard]] const std::array<std::uint8_t, NAMETABLE_SIZE>& nametable() const { return nametable_; }
  [[nodiscard]] std::array<std::uint8_t, NAMETABLE_SIZE>& nametable() { return nametable_; }
  [[nodiscard]] const std::array<std::uint8_t, TILE_BANK_TABLE_SIZE>& tileBanks() const { return tileBanks_; }
  [[nodiscard]] std::array<std::uint8_t, TILE_BANK_TABLE_SIZE>& tileBanks() { return tileBanks_; }
  [[nodiscard]] const std::array<std::uint8_t, REGISTER_COUNT>& registers() const { return regs_; }
  [[nodiscard]] bool loadMode() const { return loadMode_; }
  /**
   * 软盘游戏开始运行、要把制式换成 NTSC 时调用它（参数为 true）；
   * 主机把 PPU 与 APU 换成相应的帧长与频率。
   */
  void setVideoModeHandler(std::function<void(bool)> handler) { videoModeChanged_ = std::move(handler); }
  /** PPU 的 $2006 把地址装入 v 之后调用：地址落在名称表里时按开机画面的规则选 $1000 的字符页。 */
  void onVideoAddressLoaded(std::uint16_t address) {
    if ((address >> 12) == 2U) latchLogoBank(address);
  }
  [[nodiscard]] bool diskGame() const { return diskGame_; }
  [[nodiscard]] std::uint8_t diskType() const { return diskType_; }
  /** 周期计数器现在的值。 */
  [[nodiscard]] std::uint16_t counterValue() const;
  [[nodiscard]] bool counterIrqPending() const { return counterIrqPending_; }
  [[nodiscard]] bool lineIrqPending() const { return lineIrqPending_; }
  [[nodiscard]] bool mouseLineIrq() const { return mouseLineIrq_; }
  /** 把录放器上次混音之后到现在的输出混进 samples（主机取声音时调用）。 */
  void mixVoiceInto(std::vector<float>& samples);
  /** $8000-$FFFF 现在读到的字节（不产生副作用）。 */
  [[nodiscard]] std::uint8_t peekProgram(std::uint16_t address) const;

  /** CPU 地址现在落在哪块存储里（调试用）。 */
  struct CpuLocation {
    enum class Kind : std::uint8_t { None, Register, BoardRam, Rom, ProgramRam, GameRam, SaveRam };
    Kind kind{Kind::None};
    std::size_t offset{0};
  };
  [[nodiscard]] CpuLocation locate(std::uint16_t address) const;

  /** PPU 地址现在落在哪块存储里（调试用）。 */
  struct VideoLocation {
    enum class Kind : std::uint8_t { CharacterRam, SmallCharacterRam, Nametable };
    Kind kind{Kind::CharacterRam};
    std::size_t offset{0};
  };
  [[nodiscard]] VideoLocation locateVideo(std::uint16_t address) const;

  /**
   * 存档：各块存储、整机寄存器与映射、软盘游戏的状态、
   * 两个计数器、光盘机、语音录放器与等待中的事件；
   * ROM 与并口上打印机进行中的页不存，三个 mapper 芯片、键盘与鼠标由主机存。
   */
  void saveState(contracts::hardware::StateWriter& out) const;
  /** 读档：调度器已经按存档恢复了时钟，这里把帧时钟等事件按原编号登记回来；不通知制式回调。 */
  void loadState(contracts::hardware::StateReader& in);

 private:
  /** 程序窗口里一个 8K 页的来源。 */
  struct ProgramBank {
    enum class Kind : std::uint8_t { Rom, GameRam };
    Kind kind{Kind::Rom};
    std::uint32_t page{0};
  };

  /** PPU 总线上一个 1K 页的来源。 */
  struct VideoBank {
    enum class Kind : std::uint8_t { CharacterRam, SmallCharacterRam, Nametable };
    Kind kind{Kind::CharacterRam};
    std::uint32_t page{0};
  };

  /** 名称表连接方式；数值与软盘游戏里 $41A4、$42FC 的字段一致。 */
  enum class Mirroring : std::uint8_t { Horizontal = 0, Vertical = 1, FourScreen = 2, ScreenA = 3, ScreenB = 4 };

  /** CPU 侧：$4100-$FFFF。 */
  class CpuSide final : public contracts::hardware::BusDevice {
   public:
    explicit CpuSide(BungBoard& board) : board_(board) {}
    contracts::hardware::BusRead read(std::uint16_t address) override;
    contracts::hardware::BusRead peek(std::uint16_t address) override;
    void write(std::uint16_t address, std::uint8_t value) override;

   private:
    BungBoard& board_;
  };

  /** PPU 侧：图案区与名称表。 */
  class VideoSide final : public contracts::hardware::BusDevice {
   public:
    explicit VideoSide(BungBoard& board) : board_(board) {}
    contracts::hardware::BusRead read(std::uint16_t address) override;
    contracts::hardware::BusRead peek(std::uint16_t address) override;
    void write(std::uint16_t address, std::uint8_t value) override;

   private:
    BungBoard& board_;
  };

  /** $2000-$3FFF：把读写交给 PPU，读 $2007 时让显存侧知道这是 CPU 的读。 */
  class PpuPort final : public contracts::hardware::BusDevice {
   public:
    explicit PpuPort(BungBoard& board) : board_(board) {}
    contracts::hardware::BusRead read(std::uint16_t address) override;
    contracts::hardware::BusRead peek(std::uint16_t address) override;
    void write(std::uint16_t address, std::uint8_t value) override;

   private:
    BungBoard& board_;
  };

  // ---- 寄存器的各个字段
  [[nodiscard]] bool kw3000() const { return bios_ == Bios::Kw3000; }
  /** KW3000 的 $6000-$7FFF：$41B4 位 7 打开时是 $41B7 选的 8K 存档 RAM 页，否则是第 0 页（不能写）。 */
  [[nodiscard]] bool kw3000SaveRamOpen() const { return (regs_[0x34] & 0x80U) != 0; }
  [[nodiscard]] std::size_t kw3000SaveOffset(std::uint16_t address) const { return (kw3000SaveRamOpen() ? static_cast<std::size_t>(regs_[0x37] & 3U) << 13 : 0U) | (address & 0x1FFFU); }
  /** KW3000 装载模式下 $8000-$BFFF 的 16K 程序 RAM 页：读写都用 $4190 选的页。 */
  [[nodiscard]] std::size_t kw3000RamOffset(std::uint16_t address) const { return (static_cast<std::size_t>(regs_[0x10] & ((programMask() << 1) | 1U)) << 14) | (address & 0x3FFFU); }
  /** KW3000 装载模式下 $C000-$DFFF 的 8K BIOS 页（$41B4 位 3-0）与 $E000-$FFFF（BIOS 的前 8K）。 */
  [[nodiscard]] std::size_t kw3000RomOffset(std::uint16_t address) const { return address >= 0xE000U ? address - 0xE000U : (static_cast<std::size_t>(regs_[0x34] & 0x0FU) << 13) | (address & 0x1FFFU); }
  [[nodiscard]] bool saveRamEnabled() const { return (regs_[0x00] & 0x80) != 0; }
  [[nodiscard]] std::uint8_t biosPage() const { return regs_[0x00] & 0x07; }
  [[nodiscard]] std::uint8_t biosGroup() const { return regs_[0x2F] & 0x03; }
  [[nodiscard]] std::uint8_t machineMode() const { return (regs_[0x01] >> 4) & 0x03; }
  [[nodiscard]] std::uint8_t programSize() const { return (regs_[0x01] >> 2) & 0x03; }
  [[nodiscard]] std::uint8_t characterSize() const { return regs_[0x01] & 0x03; }
  [[nodiscard]] bool ownGame() const { return (regs_[0x01] & 0x40) != 0; }
  [[nodiscard]] bool mmc2Mode() const { return (regs_[0x01] & 0x80) != 0; }
  [[nodiscard]] std::uint8_t mirrorType() const { return (regs_[0x02] >> 4) & 0x07; }
  [[nodiscard]] std::uint8_t counterMode() const { return regs_[0x02] & 0x03; }
  [[nodiscard]] std::uint8_t programMask() const { return (regs_[0x03] >> 4) & 0x0F; }
  [[nodiscard]] std::uint8_t characterMask() const { return regs_[0x03] & 0x0F; }
  [[nodiscard]] bool oldGameMode() const { return machineMode() == MACHINE_OLD; }
  [[nodiscard]] bool systemMode() const { return machineMode() == MACHINE_NEW; }
  [[nodiscard]] bool mmc1Mode() const { return machineMode() == MACHINE_MMC1; }
  [[nodiscard]] bool mmc3Mode() const { return machineMode() == MACHINE_MMC3; }

  // ---- CPU 侧
  std::uint8_t readCpu(std::uint16_t address, bool sideEffects, std::uint8_t& drivenMask);
  std::uint8_t readLow(std::uint16_t address, bool sideEffects);
  void writeLow(std::uint16_t address, std::uint8_t value);
  [[nodiscard]] std::uint8_t readSaveWindow(std::uint16_t address) const;
  void writeSaveWindow(std::uint16_t address, std::uint8_t value);
  [[nodiscard]] std::uint8_t readHigh(std::uint16_t address) const;
  void writeHigh(std::uint16_t address, std::uint8_t value);
  [[nodiscard]] std::uint8_t readSystemBank(std::uint16_t address) const;
  void writeSystemBank(std::uint16_t address, std::uint8_t value);
  [[nodiscard]] std::size_t systemBankOffset(std::uint16_t address) const;
  void writeCharacterRegister(std::uint16_t address, std::uint8_t value);
  void handOver(std::uint16_t address, std::uint8_t value);
  void startDiskGame(std::uint8_t value);

  // ---- 程序窗口（$8000-$FFFF 的四个 8K 页）
  void setRomBanks(unsigned first, unsigned second, unsigned third, unsigned fourth);
  void setGameBank8K(unsigned slot, unsigned bank);
  void setGameBank16K(unsigned slot, unsigned bank);
  void setGameBank32K(unsigned bank);
  void setGameBanks(unsigned first, unsigned second, unsigned third, unsigned fourth);
  void setGameProgram(std::uint8_t value);

  // ---- 视频映射（PPU 总线的 12 个 1K 页：8 个图案页与 4 个名称表）
  void setCharacterBank1K(unsigned slot, unsigned bank);
  void setCharacterBank2K(unsigned slot, unsigned bank);
  void setCharacterBank4K(unsigned slot, unsigned bank);
  void setCharacterBank8K(unsigned bank);
  void setSmallCharacterBank1K(unsigned slot, unsigned bank);
  void setVramMirror(unsigned type);
  void mirrorSync();
  void setGameNametableRam(std::uint8_t data);

  // ---- 软盘游戏的 mapper 芯片
  void resetGameChips();
  void applyMmc1();
  void applyMmc3();
  void applyMmc2();
  void applyChipMirroring(contracts::hardware::MapperCircuit& chip);
  [[nodiscard]] unsigned gameFixedBank(unsigned chipPage) const;

  // ---- 视频侧
  std::uint8_t readVideo(std::uint16_t address, bool cpuRead);
  void writeVideo(std::uint16_t address, std::uint8_t value);
  [[nodiscard]] std::uint8_t readMapped(std::uint16_t address) const;
  void writeMapped(std::uint16_t address, std::uint8_t value);
  std::uint8_t readTile(std::uint16_t address);
  [[nodiscard]] std::size_t tileBankIndex(std::uint16_t address) const;
  [[nodiscard]] std::uint8_t readTileFromCharacterRam(unsigned bank4K, std::uint16_t tileAddress) const;
  [[nodiscard]] bool backgroundFetch() const;

  // ---- IRQ
  void updateIrq();
  [[nodiscard]] bool keyboardConnected() const { return !diskGame_ || ownGame(); }
  /** 周期计数器按现在的时间走到的值（不改变状态）。 */
  [[nodiscard]] std::uint16_t counterAt(contracts::hardware::MasterTime now) const;
  /** 把走过的时间折进计数。 */
  void materializeCounter();
  /** 计数器的状态变了（值、允许位或模式）：先把走过的时间折进计数，再重新登记到点的事件。 */
  void rearmCounter();
  /** 现在这个时刻所在的帧的起点与扫描线序号（按帧时钟推算）。 */
  [[nodiscard]] contracts::hardware::MasterTime frameStartAt(contracts::hardware::MasterTime now) const;
  [[nodiscard]] int scanlineAt(contracts::hardware::MasterTime now) const;
  /** 行计数器的状态变了（模式、允许位）：重新登记下一条扫描线的事件。 */
  void rearmLineClock();
  /** 鼠标的行中断是否开着：KW 的 $41B6 开了鼠标线，且系统程序把 IRQ 入口接到了自己的处理程序。 */
  [[nodiscard]] bool mouseLineArmed() const;
  /** 每帧一次，在取走鼠标位移之前：有位移或按键变化就置鼠标的行中断。 */
  void mouseLineClock();
  /** NumLock 开着（系统程序自己的 Shift 标志字节 $FFED 位 5）时，光标、编辑这一组扩展键要带假 Shift。 */
  [[nodiscard]] bool numLockFakeShiftWanted(std::uint8_t key) const;

  // ---- KW 的语音录放器（$41AB）
  /** 一个编码位占的 CPU 周期数（24576 位/秒）与滤波的步长、限幅。 */
  static constexpr double VOICE_CPU_CYCLES_PER_BIT = 72.1618;
  static constexpr std::int32_t VOICE_STEP = 80;
  static constexpr std::int32_t VOICE_LIMIT = 4000;
  /** 写 $41AB：位 2 录音、位 1 放音，位 0 是放音时送出的位。 */
  void voiceWrite(std::uint8_t value);
  /** 按时间把时钟与输出推进到 now。 */
  void voiceAdvance(contracts::hardware::MasterTime now);
  /** 一个编码位：放音时按 direction 上下一步，停止后以 0 让输出慢慢回到静音；电平变化记进混音器。 */
  void voiceStep(std::int32_t direction, double when);

  // ---- 帧时钟里做的事
  void frameSync();
  void depositMouseReport();
  /** 开机画面（$4194 为 $40-$43）：按名称表地址的行组选 $1000 的 4K 字符页。 */
  void latchLogoBank(std::uint16_t address);
  [[nodiscard]] std::uint8_t detectDiskType() const;
  /** 程序在软驱控制器复位着（DOR 位 2 为 0）时就发命令字节：先放开复位，命令才进得去。 */
  void releaseFloppyReset();

  // ---- KW 的光盘机接口（$41AE 数据口、$41AF 位 7 有数据）：只做“有光盘机、光盘仓是空的”
  /** 机器写给光盘机的一个字节：命令字节或命令的参数。 */
  void cdWrite(std::uint8_t value);
  /** 机器从光盘机读一个应答字节，没有等着读的字节时为 0。 */
  std::uint8_t cdRead();
  [[nodiscard]] bool cdDataAvailable() const { return cdReplyPosition_ < CD_REPLY_SIZE; }
  /** 把对当前命令的 8 字节应答排进队列（空仓）。 */
  void cdQueueReply();

  /** 光盘机的应答长度（字节），以及带参数的命令要再收几个参数字节。 */
  static constexpr unsigned CD_REPLY_SIZE = 8;
  static constexpr unsigned CD_PARAMETER_COUNT = 7;
  /** 光盘机命令：低于 $A0 的字节是面板按键，$C0 及以上带 7 个参数字节。 */
  static constexpr std::uint8_t CD_COMMAND_FIRST = 0xA0;
  static constexpr std::uint8_t CD_COMMAND_WITH_PARAMETERS = 0xC0;
  static constexpr std::uint8_t CD_COMMAND_POSITION = 0xC5;
  static constexpr std::uint8_t CD_COMMAND_NONE = 0xFF;
  static constexpr std::uint8_t MACHINE_OLD = 0;
  static constexpr std::uint8_t MACHINE_NEW = 1;
  static constexpr std::uint8_t MACHINE_MMC1 = 2;
  static constexpr std::uint8_t MACHINE_MMC3 = 3;
  static constexpr std::uint32_t TAG_FRAME = 0;
  static constexpr std::uint32_t TAG_COUNTER = 1;
  static constexpr std::uint32_t TAG_LINE = 2;

  contracts::hardware::Scheduler& scheduler_;
  contracts::hardware::IrqLine& irq_;
  contracts::hardware::SignalSource counterSource_;
  contracts::hardware::SignalSource keyboardSource_;
  contracts::hardware::SignalSource mouseSource_;
  logic::hardware::Ppu2c02& ppu_;
  FdcPortBridge floppy_;
  contracts::hardware::FloppyDrive& drive_;
  logic::hardware::SpeechLpc& speech_;
  logic::hardware::KeyboardBung& keyboard_;
  logic::hardware::MouseBung& mouse_;
  GameChips chips_;
  contracts::hardware::ParallelPort* printer_;
  /** 并口的数据寄存器（$4184）与控制寄存器（$4186，位 0 是选通）。 */
  std::uint8_t lptData_{0};
  std::uint8_t lptControl_{0};
  std::function<std::uint8_t(std::uint16_t)> readInternalRam_;
  contracts::hardware::MasterTime lineTicks_;
  contracts::hardware::MasterTime cpuCycleTicks_;

  CpuSide cpuSide_{*this};
  VideoSide videoSide_{*this};
  PpuPort ppuPort_{*this};

  std::vector<std::uint8_t> rom_;
  /** BIOS 的种类（由 ROM 认出）。 */
  Bios bios_{Bios::Standard};
  /** 光盘机的应答：已排好的 8 个字节、下一个要读的位置（等于 CD_REPLY_SIZE 表示没有等着读的字节）。 */
  std::array<std::uint8_t, CD_REPLY_SIZE> cdReply_{};
  unsigned cdReplyPosition_{CD_REPLY_SIZE};
  /** 最近一个命令字节、还要收的参数字节数。 */
  std::uint8_t cdCommand_{0};
  unsigned cdParametersLeft_{0};
  std::vector<std::uint8_t> programRam_;
  std::vector<std::uint8_t> gameRam_;
  std::vector<std::uint8_t> saveRam_;
  std::vector<std::uint8_t> characterRam_;
  std::vector<std::uint8_t> smallCharacterRam_;
  std::vector<std::uint8_t> boardRam_;
  std::array<std::uint8_t, NAMETABLE_SIZE> nametable_{};
  /** 每个名称表字节所属的字符页（外部锁存），按名称表奇偶两个 1K 页存放。 */
  std::array<std::uint8_t, TILE_BANK_TABLE_SIZE> tileBanks_{};

  // 寄存器与映射
  std::array<std::uint8_t, REGISTER_COUNT> regs_{};
  bool loadMode_{true};
  std::array<ProgramBank, 4> programBanks_{};
  std::array<VideoBank, 12> videoBanks_{};
  /** 游戏程序 RAM 的 8K 页数（软盘游戏开始时按 $4183 定）与固定页的参照。 */
  unsigned gameProgramPages_{4};
  /** 游戏字符数据的 8K 页数（取自内部 RAM 的 $0609）。 */
  unsigned gameCharacterPages_{0};
  std::uint8_t gameMode_{0};
  /** 名称表连接的当前值（$42FC-$42FF 与 $41A4 给出，MirrorSync 取用）。 */
  unsigned mirroring_{0};

  // 软盘与游戏
  bool diskGame_{false};
  bool gameStarted_{false};
  /** 软盘游戏的制式已经选过（每次复位后只选一次）。 */
  bool videoModeSet_{false};
  /** 现在与下一帧起用的每帧行数：换制式在 PPU 的下一帧才生效，帧时钟也要到那时才换。 */
  int linesPerFrame_{LINES_PER_FRAME};
  int pendingLinesPerFrame_{LINES_PER_FRAME};
  std::function<void(bool)> videoModeChanged_{};
  bool haveDisk_{false};
  std::uint8_t diskType_{0};
  bool externalLatch_{true};
  /** 图形屏幕已装入自己的字符页表：背景与精灵共用图案表时改按那张表取页。 */
  bool autoBank_{false};
  /** 最近一次背景取指里名称表字节的地址。 */
  std::uint16_t lastNametableAddress_{0x2000};
  /** CPU 经 $2007 读显存期间为真，此时不走外部锁存。 */
  bool cpuVideoRead_{false};

  // 周期计数器
  bool irqEnabled_{false};
  bool counterIrqPending_{false};
  std::uint16_t counterBase_{0};
  contracts::hardware::MasterTime counterRef_{0};
  bool counterRunning_{false};
  bool counterDown_{false};
  contracts::hardware::EventId counterEvent_{contracts::hardware::NO_EVENT};

  // 行计数器（$4182 位 1-0 为 1）：按可见行数，8 位计数回零时发 IRQ，保持到程序写 $41A3 为 0
  std::uint8_t lineCounter_{0};
  int lastIrqScanline_{-2};
  bool lineIrqPending_{false};
  contracts::hardware::EventId lineEvent_{contracts::hardware::NO_EVENT};

  // 鼠标的行中断（$418F 位 3）：有位移或按键变化时置位，程序写 $41B6 应答
  bool mouseLineIrq_{false};
  std::uint8_t lastMouseButtons_{0};

  // KW 的语音录放器：0 空闲、1 放音、2 录音；时钟每半个位周期翻转一次
  hardware::VoiceMixer voiceMixer_;
  std::uint8_t voiceMode_{0};
  bool voiceClock_{false};
  std::uint8_t voiceInBit_{0};
  std::uint8_t voiceOutBit_{0};
  double voiceBitTicks_{0};
  double voiceNextEdge_{0};
  double voiceNextDecay_{0};
  std::int32_t voiceLevel_{0};
  std::int32_t voiceLowPass1_{0};
  std::int32_t voiceLowPass2_{0};
  std::int32_t voiceDcLevel_{0};
  std::int16_t voiceLastOutput_{0};
  contracts::hardware::EventId frameEvent_{contracts::hardware::NO_EVENT};
  contracts::hardware::MasterTime nextFrameTime_{0};
};

}  // namespace ember::bootstrap
