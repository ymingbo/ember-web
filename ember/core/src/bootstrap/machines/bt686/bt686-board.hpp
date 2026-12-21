/*
 * ------------------------------------------------------------------------
 * 名称：bt686-board.hpp
 * 说明：主机型号 bt686（八通 BT-686 学习机）主板上的存储与寄存器：内置 ROM、
 *       两个短扩展槽（槽 2 是系统卡槽、槽 3 是 SLOT_D）、8K 工作 RAM、32K 字符 RAM、2K 名称表显存，
 *       以及锁存器、$4500 页号、软驱控制器、语音芯片与逐位送打印字节的接线。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：这是主机型号自己的胶合逻辑，只由 bt686.cpp 创建并挂到总线上；
 *       CPU 地址 $4020-$FFFF：
 *         $4100-$411F 是 16 个一位锁存器，读写都设置：地址位 3-1 选锁存器、位 0 是新值，
 *         位 4 选第二组（锁存器 8-15），在 $4100-$41FF 里重复；上电与复位全部为 0；
 *         $4200 写软驱控制器寄存器 7、$4201 写寄存器 2、$4205 写寄存器 5，
 *         $4300-$4307 读寄存器 0-7；$4500 写 32K 页号；
 *         $4600 读位 7 是语音芯片可以写，写是语音数据；
 *         $4700 写：每次把写入值的位 7 移进打印字节，锁存器 7 从 1 变 0 时把它送给打印机；
 *         $6000-$7FFF 是 8K 工作 RAM；
 *         $8000-$FFFF 由锁存器 1、0 和 32K 页号选来源：
 *           1 清 0 清：内置 ROM；1 置 0 清：槽 2（槽是空的读开放总线；新主板锁存器 10 为 0
 *           时是内置系统）；1 清 0 置：槽 3；1 置 0 置：卡带口，读开放总线；
 *           锁存器 4 为 1 时写 $8000-$FFFF 把写入值装入页号，否则写进 128K 内存卡；
 *         ROM 卡按页号低位取页（2 的幂页数的卡按页数回绕）；
 *         128K 内存卡：$8000-$BFFF 是页号位 1-0 选的 32K 块的下半（位 2 为 1 时上半），
 *           $C000-$FFFF 是页号选的块的上半，锁存器 5 为 1 时固定是卡的最后 16K；
 *         锁存器 3：水平镜像；锁存器 2（旧主板还有锁存器 11）：分带，屏幕分成四条，
 *           每条的 $1000-$1FFF 取自自己的 4K 字符 RAM，当前带是总线上最近一次名称表地址的位 9-8；
 *         新主板：锁存器 10 为 0 时槽 2 的位置是主板上的内置系统；
 *       PPU 地址：$0000-$0FFF 是字符 RAM 的第 0 个 4K，$1000-$1FFF 是第 1 个 4K（分带时是带号 * 2 + 1 个），
 *       $2000-$2FFF 是名称表显存（2K，按锁存器 3 水平或垂直镜像）。
 *       型号按内置 ROM 的 CRC-32 认：512K 的 B4300B49 是旧主板，其余（含 1MB 的整个 BT040）是新主板。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/slot-cards.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "logic/hardware/fdc-upd765/fdc-upd765.hpp"
#include "logic/hardware/speech-lpc/speech-lpc.hpp"

namespace ember::bootstrap {

/** 八通 BT-686 主板。 */
class Bt686Board final {
 public:
  /** 内置 ROM（旧主板的 BT686-3，新主板 BT040 的前半）的容量（字节）。 */
  static constexpr std::size_t MASK_ROM_SIZE = 512 * 1024;
  /** 新主板的内置系统（BT040 的后半）的容量（字节）。 */
  static constexpr std::size_t BUILT_IN_SYSTEM_SIZE = 512 * 1024;
  /** 一个页（$8000-$FFFF）的大小。 */
  /* 不叫 PAGE_SIZE：Emscripten 的 bits/limits.h 把 PAGE_SIZE 定义成宏。 */
  static constexpr std::size_t BANK_PAGE_SIZE = 32 * 1024;
  /** 128K 内存卡的容量（字节）。 */
  static constexpr std::size_t MEMORY_CARD_SIZE = 128 * 1024;
  /** 工作 RAM 的容量（字节），在 $6000-$7FFF。 */
  static constexpr std::size_t WORK_RAM_SIZE = 8 * 1024;
  /** 字符 RAM 的容量（字节）。 */
  static constexpr std::size_t CHARACTER_RAM_SIZE = 32 * 1024;
  /** 名称表显存的容量（字节）。 */
  static constexpr std::size_t NAMETABLE_SIZE = 2048;
  /** 扩展槽的个数（槽 2 与槽 3）。 */
  static constexpr std::size_t SLOT_COUNT = 2;
  /** ROM 卡的最大大小。 */
  static constexpr std::size_t CARD_MAX_SIZE = 4 * 1024 * 1024;
  /** 旧主板内置 ROM 的 CRC-32，新主板 BT040 前半与内置系统的 CRC-32。 */
  static constexpr std::uint32_t OLDER_ROM_CRC = 0xB4300B49U;
  static constexpr std::uint32_t NEWER_ROM_CRC = 0x5E8FCE83U;
  static constexpr std::uint32_t BUILT_IN_SYSTEM_CRC = 0x7DFD0011U;

  /** 主板型号。 */
  enum class Board : std::uint8_t { Older, Newer };

  /** 一个扩展槽里的卡。 */
  struct Slot {
    enum class Kind : std::uint8_t { Empty, Rom, Memory };
    Kind kind{Kind::Empty};
    /** ROM 卡的文件名与内容的 CRC-32。 */
    std::string file;
    std::uint32_t crc{0};
    /** ROM 卡的内容。 */
    std::vector<std::uint8_t> rom;
  };

  /** CPU 地址对应的存储位置。 */
  struct CpuLocation {
    enum class Kind : std::uint8_t { None, Register, Rom, BuiltInSystem, SlotCard, MemoryCard, WorkRam, OpenBus };
    Kind kind{Kind::None};
    std::size_t offset{0};
    /** 槽里的卡（SlotCard）：0 是槽 2，1 是槽 3。 */
    unsigned slot{0};
  };

  /**
   * @param rom 机型 ROM：512K 的内置 ROM，或 1MB 的整个新主板 BT040（前半内置 ROM，后半内置系统）。
   * @param fdc 软驱控制器。
   * @param speech 语音芯片（裕兴接线变体）。
   * @param printer 并口打印机。
   * @param cards 扩展槽配置：槽 2 与槽 3 里的 ROM 卡或 128K 内存卡；cards.source 用来在读档时把存档里记下的 ROM 卡换回来。
   * @throws shared::CoreError hardware.invalidArgument：ROM 大小不对，或卡不合格。
   */
  Bt686Board(std::vector<std::uint8_t> rom, logic::hardware::FdcUpd765& fdc, logic::hardware::SpeechLpc& speech, contracts::hardware::ParallelPort& printer, const contracts::hardware::SlotCardConfig& cards = {});

  Bt686Board(const Bt686Board&) = delete;
  Bt686Board& operator=(const Bt686Board&) = delete;

  /** CPU 总线上 $4020-$FFFF 的设备。 */
  contracts::hardware::BusDevice& cpuSide() { return cpuSide_; }
  /** PPU 总线上 $0000-$3EFF 的设备。 */
  contracts::hardware::BusDevice& videoSide() { return videoSide_; }

  /** 复位：锁存器、页号与语音、打印的状态回到初值；上电时存储另外清为上电的内容。 */
  void reset(bool power);

  /** PPU 的 $2006 把地址装入 v 之后调用：分带时当前带取这个名称表地址的位 9-8。 */
  void onVideoAddressLoaded(std::uint16_t address) { trackBand(address); }

  /* 调试与测试用 */
  [[nodiscard]] Board board() const { return board_; }
  [[nodiscard]] const std::vector<std::uint8_t>& rom() const { return rom_; }
  [[nodiscard]] const std::vector<std::uint8_t>& builtInSystem() const { return builtInSystem_; }
  [[nodiscard]] const std::vector<std::uint8_t>& memoryCard() const { return memoryCard_; }
  [[nodiscard]] std::vector<std::uint8_t>& memoryCard() { return memoryCard_; }
  [[nodiscard]] const std::vector<std::uint8_t>& workRam() const { return workRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& workRam() { return workRam_; }
  [[nodiscard]] const std::vector<std::uint8_t>& characterRam() const { return characterRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& characterRam() { return characterRam_; }
  [[nodiscard]] const std::array<std::uint8_t, NAMETABLE_SIZE>& nametable() const { return nametable_; }
  [[nodiscard]] std::array<std::uint8_t, NAMETABLE_SIZE>& nametable() { return nametable_; }
  [[nodiscard]] const Slot& slotCard(std::size_t index) const { return slots_[index]; }
  /** 锁存器 number（0 到 15）现在的值。 */
  [[nodiscard]] bool latch(unsigned number) const { return number < 8 ? ((latches_ >> number) & 1U) != 0 : ((latches2_ >> (number - 8)) & 1U) != 0; }
  [[nodiscard]] std::uint8_t pageRegister() const { return page_; }
  [[nodiscard]] bool horizontalMirroring() const { return latch(3); }
  [[nodiscard]] bool banded() const { return latch(2) || (board_ == Board::Older && latch(11)); }
  [[nodiscard]] std::uint8_t band() const { return band_; }
  [[nodiscard]] std::uint8_t printShift() const { return printShift_; }
  /** CPU 地址当前对应的存储位置。 */
  [[nodiscard]] CpuLocation locate(std::uint16_t address) const;
  /** PPU 地址（$0000-$3EFF）当前对应的位置：图案区给字符 RAM 的偏移，名称表给显存偏移。 */
  [[nodiscard]] std::size_t locateVideo(std::uint16_t address, bool& isPattern) const;

  /** 存档：存储、锁存器、页号、分带与送字节的状态、扩展槽里的卡（ROM 卡只存文件名与 CRC-32）。 */
  void saveState(contracts::hardware::StateWriter& out) const;
  void loadState(contracts::hardware::StateReader& in);

 private:
  /** CPU 侧：$4020-$FFFF。 */
  class CpuSide final : public contracts::hardware::BusDevice {
   public:
    explicit CpuSide(Bt686Board& board) : board_(board) {}
    contracts::hardware::BusRead read(std::uint16_t address) override;
    contracts::hardware::BusRead peek(std::uint16_t address) override;
    void write(std::uint16_t address, std::uint8_t value) override;

   private:
    Bt686Board& board_;
  };

  /** PPU 侧：图案区与名称表。 */
  class VideoSide final : public contracts::hardware::BusDevice {
   public:
    explicit VideoSide(Bt686Board& board) : board_(board) {}
    contracts::hardware::BusRead read(std::uint16_t address) override;
    contracts::hardware::BusRead peek(std::uint16_t address) override;
    void write(std::uint16_t address, std::uint8_t value) override;

   private:
    Bt686Board& board_;
  };

  contracts::hardware::BusRead readCpu(std::uint16_t address, bool sideEffects);
  void writeCpu(std::uint16_t address, std::uint8_t value);
  /** 访问 $4100-$41FF 设置一个锁存器。 */
  void setLatch(std::uint16_t address);
  void writeSpeech(std::uint8_t value);
  void endSpeechPhrase();
  void trackBand(std::uint16_t address);
  /** 卡的页：卡的大小按 32K 一页，页号低位取页，2 的幂页数的卡回绕。 */
  [[nodiscard]] std::size_t cardPageOffset(const Slot& slot) const;
  /** 128K 内存卡 $8000-$BFFF 与 $C000-$FFFF 两个半窗口在卡里的偏移。 */
  [[nodiscard]] std::size_t memoryLowOffset() const;
  [[nodiscard]] std::size_t memoryHighOffset() const;
  /** 现在 $8000-$FFFF 的来源槽（0 槽 2、1 槽 3）；-1 表示内置 ROM，-2 表示什么也没有。 */
  [[nodiscard]] int windowSource() const;
  void restoreSlot(std::size_t index, Slot::Kind kind, const std::string& file, std::uint32_t crc);
  [[nodiscard]] std::size_t nametableOffset(std::uint16_t address) const;

  logic::hardware::FdcUpd765& fdc_;
  logic::hardware::SpeechLpc& speech_;
  contracts::hardware::ParallelPort& printer_;
  std::shared_ptr<const contracts::hardware::CardRomSource> cardSource_;
  Board board_{Board::Newer};

  CpuSide cpuSide_{*this};
  VideoSide videoSide_{*this};

  std::vector<std::uint8_t> rom_;
  std::vector<std::uint8_t> builtInSystem_;
  std::array<Slot, SLOT_COUNT> slots_{};
  std::vector<std::uint8_t> memoryCard_;
  std::vector<std::uint8_t> workRam_;
  std::vector<std::uint8_t> characterRam_;
  std::array<std::uint8_t, NAMETABLE_SIZE> nametable_{};

  std::uint8_t latches_{0};
  std::uint8_t latches2_{0};
  std::uint8_t page_{0};
  std::uint8_t band_{0};
  std::uint8_t printShift_{0};
  /** 语音的送法：0 还没决定，1 半字节，2 整字节。 */
  std::uint8_t speechFormat_{0};
  bool speechInHeader_{true};
  std::uint8_t speechStops_{0};
};

}  /* namespace ember::bootstrap */
