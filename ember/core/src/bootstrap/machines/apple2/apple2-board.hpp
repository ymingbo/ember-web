/*
 * ------------------------------------------------------------------------
 * 名称：apple2-board.hpp
 * 说明：苹果 II/II+ 的主板：48K 主存、语言卡的 16K 存储、12K 系统 ROM（$D000-$FFFF）、
 *       $C000-$C0FF 的软开关与 I/O、槽 6 的 Disk II 接口卡（引导 PROM）；
 *       整个 CPU 地址空间都由本板译码。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-29
 * 备注：CPU 读的译码（见 locateRead）：
 *         $0000-$BFFF 主存（48K）；$C000-$C0FF 软开关与 I/O；
 *         $C100-$C7FF 插槽 ROM：槽 1 装了打印机接口卡（$C100 起 26 字节的驱动程序与
 *         $C1C0-$C1C7 的状态寄存器，见 printer-card.hpp），槽 6 装了 Disk II 接口卡
 *         （$C600-$C6FF 读它的引导 PROM），其余槽空着；$C800-$CFFF 是接口卡的扩展 ROM 区，
 *         没有卡用，读不驱动数据线；
 *         $D000-$FFFF：语言卡读 RAM 时读语言卡存储，否则读系统 ROM；
 *       写：$0000-$BFFF 写主存；$C000-$C0FF 写软开关与 I/O；$C100-$CFFF 忽略；
 *       $D000-$FFFF 语言卡写允许时写语言卡存储，否则忽略；
 *       语言卡（$C080-$C08F）：A3 为 0 选 bank 2（$D000-$DFFF），为 1 选 bank 1；
 *       读访问：A1A0 为 00 与 11 读 RAM、01 与 10 读 ROM；连续两次读奇数地址才打开写允许，
 *       读偶数地址立即禁止写并清零计数；写访问只换 bank，不改读/写模式与计数（真机规则）；
 *       软开关：$C000-$C00F 读键盘，写没有作用（//e 的存储开关在这两种机型上不存在）；
 *       $C010 读写清键盘标志，$C011-$C01F 读状态（位 7）：只有 $C011（语言卡 bank 2）与
 *       $C012（语言卡读 RAM）有定义，其余位读 0；
 *       $C020 磁带输出翻转，$C030 扬声器翻转，$C050-$C057 显示开关，$C058-$C05F 四个信号输出；
 *       $C060 磁带输入、$C061 与 $C062 游戏接口的按键 0 与 1（手柄的 A 与 B 和两个苹果键）、
 *       $C063 读 Shift 键是否按着、$C064-$C067 模拟手柄 0 到 3 的计时、$C070 触发模拟手柄计时；
 *       $C0E0-$C0EF Disk II 接口卡（槽 6）的 16 个软开关；
 *       $C090、$C091 槽 1 打印机接口卡的数据寄存器与文本口（写）；
 *       槽 4 的汉卡（128K 内存卡，装了才有，见 ram-card.hpp）：设备选择地址 $C0C0-$C0CF 由卡处理；
 *       卡驱动窗口时 $D000-$FFFF 的读由卡给出（优先于语言卡与系统 ROM），
 *       写允许打开时卡同时接收这段空间的写。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "bootstrap/machines/common/printer-card.hpp"
#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/clock.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "logic/hardware/disk2/disk2.hpp"
#include "logic/hardware/keyboard-apple2/keyboard-apple2.hpp"
#include "logic/hardware/speaker-1bit/speaker-1bit.hpp"
#include "logic/hardware/video-apple2/video-apple2.hpp"

namespace ember::bootstrap {

class Z80Card;
class RamCard128;

/** 苹果 II/II+ 的主板。 */
class Apple2Board final : public contracts::hardware::BusDevice, public logic::hardware::Apple2VideoSource {
 public:
  /** 系统 ROM 的大小：$D000-$FFFF 共 12K。 */
  static constexpr std::size_t ROM_SIZE = 12 * 1024;
  /** 主存的大小：48K。 */
  static constexpr std::size_t RAM_SIZE = 48 * 1024;
  /** 语言卡存储的大小：bank 1 的 4K、bank 2 的 4K 与 $E000-$FFFF 的 8K。 */
  static constexpr std::size_t LANGUAGE_CARD_SIZE = 16 * 1024;

  /** 软开关的状态。 */
  struct Switches {
    bool text{true};
    bool mixed{false};
    bool page2{false};
    bool hires{false};
    /** 四个信号输出。 */
    std::array<bool, 4> annunciators{};
    /** 语言卡：读 RAM、写允许、选 bank 2。 */
    bool lcReadRam{false};
    bool lcWriteRam{false};
    bool lcBank2{true};
    /** 连续读奇数地址的次数，到 2 打开写允许；读偶数地址清零。 */
    unsigned lcPreWrite{0};
  };

  /** CPU 地址所在的位置，调试用。 */
  struct Location {
    enum class Kind : std::uint8_t { Ram, LanguageCard, RamCard, Rom, BootProm, PrinterRom, Register, None };
    Kind kind{Kind::None};
    /**
     * 存储区里的偏移：Rom 是 ROM 文件里的偏移，BootProm 是引导 PROM 里的偏移，
     * RamCard128 是汉卡内存里的偏移，
     * PrinterRom 是打印机卡驱动程序里的偏移，
     * Register 是 $C000 起的偏移（$C100 以上是打印机卡的状态寄存器）。
     */
    std::size_t offset{0};
  };

  /**
   * @param rom 系统 ROM 的内容，必须是 ROM_SIZE 字节（$D000-$FFFF，不含文件头）。
   * @param bootProm 槽 6 Disk II 接口卡的引导 PROM（256 字节），必须活到本对象销毁。
   * @param clock 主时钟：扬声器与模拟手柄的计时用它。
   * @param keyboard 键盘。
   * @param disk Disk II 接口卡（槽 6）。
   * @param speaker 扬声器。
   * @param tape 磁带线（$C020 输出、$C060 输入）。
   * @param parallel 槽 1 打印机接口卡接的并口。
   * @param cpuTicksPerCycle 每个 CPU 周期的主时钟周期数（模拟手柄的计时按 CPU 周期换算）。
   * @throws shared::CoreError hardware.invalidArgument：ROM 大小不对。
   */
  Apple2Board(std::vector<std::uint8_t> rom, const std::array<std::uint8_t, 256>& bootProm, const contracts::hardware::Clock& clock, logic::hardware::KeyboardApple2& keyboard,
              logic::hardware::Disk2& disk, logic::hardware::Speaker1Bit& speaker, contracts::hardware::TapeLine& tape, contracts::hardware::ParallelPort& parallel, contracts::hardware::MasterTime cpuTicksPerCycle);

  /**
   * 复位。
   * @param power 上电时主存与语言卡存储填入伪随机值（真机的 DRAM 上电不归零），
   * 软开关回到默认值；软复位只让软开关回到默认值。
   */
  void reset(bool power);

  /**
   * 存档：主存、语言卡存储、软开关、手柄与磁带输出线；Z80 卡与汉卡由机型存。
   */
  void saveState(contracts::hardware::StateWriter& out) const;
  void loadState(contracts::hardware::StateReader& in);

  /** 复位打印机接口卡的并口并丢弃排好的文本行（读档时进行中的页不存）。 */
  void resetPrinter() { printerCard_.powerOn(); }

  // BusDevice
  contracts::hardware::BusRead read(std::uint16_t address) override;
  void write(std::uint16_t address, std::uint8_t value) override;
  contracts::hardware::BusRead peek(std::uint16_t address) override;

  // Apple2VideoSource
  [[nodiscard]] logic::hardware::Apple2VideoMode videoMode() const override;
  [[nodiscard]] std::uint8_t readVideoByte(std::uint16_t address) const override { return ram_[address]; }

  /**
   * 模拟手柄与按键：按手柄的按键掩码设置（方向键对应模拟手柄 0 的横向与手柄 1 的纵向，
   * A 与 B 是按键 0 与 1）。
   */
  void setPaddles(std::uint8_t buttons);

  /** 接入视频生成器（浮空总线读它扫描器正在取的字节）；不接时浮空总线读 0。 */
  void setVideo(const logic::hardware::VideoApple2* video) { video_ = video; }

  /** 接入 Z80 协处理卡（槽 4）：写 $C400-$C4FF 翻转活动 CPU；不接时这些写忽略。 */
  void setZ80Card(Z80Card* card) { z80Card_ = card; }

  /**
   * 接入汉卡（槽 4）：设备选择地址 $C0C0-$C0CF 由卡处理，
   * 卡驱动窗口时 $D000-$FFFF 的读由卡给出，写允许打开时同时接收这段空间的写；
   * 不接时这些地址没有响应。
   */
  void setRamCard(RamCard128* card) { ramCard_ = card; }

  /** CPU 读这个地址时读到的位置。 */
  [[nodiscard]] Location locateRead(std::uint16_t address) const;

  [[nodiscard]] const Switches& switches() const { return switches_; }
  [[nodiscard]] const std::vector<std::uint8_t>& rom() const { return rom_; }
  [[nodiscard]] std::vector<std::uint8_t>& ram() { return ram_; }
  [[nodiscard]] const std::vector<std::uint8_t>& ram() const { return ram_; }
  [[nodiscard]] std::vector<std::uint8_t>& languageCard() { return languageCard_; }
  [[nodiscard]] const std::vector<std::uint8_t>& languageCard() const { return languageCard_; }

 private:
  /** 读 $C000-$C0FF；side 为假时不产生副作用。 */
  contracts::hardware::BusRead readIo(std::uint8_t reg, bool side);
  void writeIo(std::uint8_t reg, std::uint8_t value);
  /** 语言卡的一次访问：读访问改读/写模式与写允许计数，写访问只换 bank。 */
  void accessLanguageCard(std::uint8_t reg, bool write);
  /** 显示开关与信号输出（$C050-$C05F）的访问。 */
  void accessVideoSwitch(std::uint8_t reg);
  /** $C011-$C01F 的状态位 7。 */
  [[nodiscard]] bool statusFlag(std::uint8_t reg) const;
  /** 语言卡存储里 CPU 地址（$D000-$FFFF）对应的偏移。 */
  [[nodiscard]] std::size_t languageCardOffset(std::uint16_t address) const;
  /** 模拟手柄 n 的计时是否还没结束。 */
  [[nodiscard]] bool paddleTiming(unsigned paddle) const;
  /** 浮空总线：视频扫描器此刻正在取的字节；没接视频时读 0。 */
  [[nodiscard]] std::uint8_t floatingBus() const;

  const contracts::hardware::Clock& clock_;
  logic::hardware::KeyboardApple2& keyboard_;
  logic::hardware::Disk2& disk_;
  logic::hardware::Speaker1Bit& speaker_;
  contracts::hardware::TapeLine& tape_;
  /** 槽 1 的打印机接口卡。 */
  PrinterCard printerCard_;
  contracts::hardware::MasterTime cpuTicksPerCycle_;

  std::vector<std::uint8_t> rom_;
  const std::array<std::uint8_t, 256>& bootProm_;
  std::vector<std::uint8_t> ram_;
  std::vector<std::uint8_t> languageCard_;
  Switches switches_;
  /** 视频生成器，浮空总线用；不拥有。 */
  const logic::hardware::VideoApple2* video_{nullptr};
  /** Z80 协处理卡（槽 4）；不拥有，为空时没有卡。 */
  Z80Card* z80Card_{nullptr};
  /** 汉卡（槽 4）；不拥有，为空时没有卡。 */
  RamCard128* ramCard_{nullptr};

  /** 磁带输出线当前的电平。 */
  bool tapeOutput_{false};
  /** 手柄按键 0 与 1，以及四个模拟手柄的值（0 到 255）。 */
  bool button0_{false};
  bool button1_{false};
  std::array<std::uint8_t, 4> paddleValues_{128, 128, 128, 128};
  /** 最近一次触发模拟手柄计时的时间。 */
  contracts::hardware::MasterTime paddleTrigger_{-1'000'000'000};
};

}  // namespace ember::bootstrap