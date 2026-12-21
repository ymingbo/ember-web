/*
 * ------------------------------------------------------------------------
 * 名称：pyramid-board.hpp
 * 说明：金字塔学习机（PEC-9588、PEC-586、PEC-686F）主板上的存储与寄存器：
 *       512K 的程序 ROM、8K 的工作 RAM、8K 的字符 RAM、2K 的名称表显存、汉字显示电路与磁带线。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：这是主机型号自己的胶合逻辑，只由 pyramid.cpp 创建并挂到总线上；
 *       两个型号共用寄存器与外设，只有 $8000-$FFFF 的程序窗口规则不同；
 *       CPU 地址 $4020-$FFFF：
 *         $4100-$5FFF 写：存入寄存器 reg[(地址>>8)&7]，
 *         随后按 reg0 重新计算镜像、汉字模式与程序窗口；
 *           reg0 位 7 是汉字模式；(reg0&$18)==$18 名称表水平镜像，否则垂直镜像；
 *         $5100 写：磁带的输出线——PEC-9588 取位 0，PEC-586 与 PEC-686F 取位 2；
 *         位 1 是打印机的选通线，从低变高时打印机取走 $5200 里的数据（没有接打印机时忽略）；
 *         磁带的输入线：PEC-9588 在 $5500 读出值的位 2（$5500 读出 $10，位 2 叠加输入线），
 *           PEC-586 与 PEC-686F 在 $5300 读出值的位 2（只驱动位 2 与位 0，
 *           其余位是开放总线，位 0 是打印机就绪：接着打印机且不忙时为 1；
 *           $5500 读出 $10）；其余 $4020-$5FFF 读到开放总线；
 *           PEC-9588 的打印机就绪线在 $4017 的位 2，
 *           由主机装配里的输入口叠加，主板只给出 printerReady；
 *         $6000-$7FFF：8K 工作 RAM；$8000-$FFFF：程序窗口，只读，写入忽略；
 *       PEC-9588 的程序窗口（16K 块，ROM 共 32 块）：由 reg0&$70 决定：
 *       $00 是 $8000 块 reg0&$F、$C000 块 31；$20 是 $8000 块 (reg0&$F)|$10、$C000 块 31；
 *         $40 是 $8000 块 reg0&$F、$C000 块 30；$60 是 $8000 块 (reg0&$F)|$10、
 *         $C000 块 30（reg0 大于等于 $6C 时是块 28）；
 *         位 4 为 1 的值不改变窗口；复位后 $8000 块 0、$C000 块 31；
 *       PEC-586 与 PEC-686F 的程序窗口：上电与复位后整个 $8000-$FFFF 是一块 32K 的“启动映像”
 *       （由 ROM 里每 16K 块末尾的两段 1K 拼成，见 pyramid-board.cpp），
 *         reg0 位 4 为 1 时整个窗口换成 ROM 的第 reg0&7 个 32K；
 *         位 4 为 0 时 reg0&$70 是 $40 或 $60 就把 $8000-$9FFF 换成
 *         ROM 的第 (reg0&$F)|$20 或 (reg0&$F)|$30 个 8K，其余仍是启动映像；
 *       PPU 地址：$0000-$1FFF 是字符 RAM，$2000-$3EFF 是名称表显存（2K，按 reg0 镜像）；
 *       汉字模式下背景的图案读取按名称表地址改写（见 mapper-chips/bitmap-text/bitmap-text.hpp）；
 *       $5600-$56FF：接着 5.25 英寸软驱控制器时（只有 PEC-9588），整页是软驱控制器的 16 个寄存器，
 *         地址的低 4 位是寄存器号，每 16 字节镜像一次（磁盘操作系统用 $5610-$561F），
 *         见 logic/hardware/disk2/disk2.hpp；写入同时也存进 reg6；调试读不碰软驱控制器；
 *       PEC-9388 与 PEC-9588 另有两个扩展槽（槽 2、槽 3）：reg0 位 4 为 1 时位 5 选槽 2、位 6 选槽 3，
 *         卡占整个 $8000-$FFFF，按 reg0 位 2-0 选 32K 页，页号超出卡的大小时 2 的幂大小的卡按大小回绕、
 *         其余的卡读最后一页；空槽读开放总线；PEC-9588 插着卡时名称表的镜像由卡决定：
 *         reg0 位 3 为 1 是垂直镜像，为 0 是水平镜像；
 *       PEC-9388 的保护芯片：写 $5400 页（reg 序号 4）按值的位 7、6、4 推进一个状态机，
 *         读 $5000-$5FFF 时在位 2-0 给出应答，位 3 与位 5 是两个锁存，位 4、6、7 是开放总线；
 *       上电后寄存器为 0，存储清零。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/slot-cards.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "logic/hardware/disk2/disk2.hpp"
#include "logic/hardware/mapper-chips/bitmap-text/bitmap-text.hpp"

namespace ember::bootstrap {

/** 金字塔学习机主板。 */
class PyramidBoard final {
 public:
  /** 主板型号：决定程序窗口的规则。 */
  enum class Model : std::uint8_t { Pec9588, Pec586, Pec9388 };

  /** 扩展槽的个数（槽 2 与槽 3）。 */
  static constexpr std::size_t SLOT_COUNT = 2;
  /** ROM 卡的页大小（字节）：卡按 32K 一页读。 */
  static constexpr std::size_t CARD_BANK_SIZE = 32 * 1024;
  /** 能插进扩展槽的 ROM 卡的最大大小：不超过 4MB。 */
  static constexpr std::size_t CARD_MAX_SIZE = 4 * 1024 * 1024;

  /** 程序 ROM 的容量（字节）。 */
  static constexpr std::size_t ROM_SIZE = 512 * 1024;
  /** 一个 8K 页的大小。 */
  /* 不叫 PAGE_SIZE：Emscripten 的 bits/limits.h 把 PAGE_SIZE 定义成宏。 */
  static constexpr std::size_t BANK_PAGE_SIZE = 8 * 1024;
  /** ROM 的 8K 页数。 */
  static constexpr std::size_t PAGE_COUNT = ROM_SIZE / BANK_PAGE_SIZE;
  /** 程序窗口的页数（$8000-$FFFF）。 */
  static constexpr std::size_t WINDOW_COUNT = 4;
  /** 启动映像的容量（字节）。 */
  static constexpr std::size_t BOOT_IMAGE_SIZE = BANK_PAGE_SIZE * WINDOW_COUNT;
  /** 工作 RAM 的容量（字节），在 $6000-$7FFF。 */
  static constexpr std::size_t WORK_RAM_SIZE = 8 * 1024;
  /** 字符 RAM 的容量（字节）。 */
  static constexpr std::size_t CHARACTER_RAM_SIZE = 8 * 1024;
  /** 名称表显存的容量（字节）。 */
  static constexpr std::size_t NAMETABLE_SIZE = 2048;
  /** 寄存器的个数。 */
  static constexpr std::size_t REGISTER_COUNT = 8;

  /** CPU 地址对应的存储位置。 */
  struct CpuLocation {
    enum class Kind : std::uint8_t { None, Register, Rom, BootImage, WorkRam, SlotCard, OpenBus };
    Kind kind{Kind::None};
    std::size_t offset{0};
    /** 槽里的卡（SlotCard）：0 是槽 2，1 是槽 3。 */
    unsigned card{0};
  };

  /** 一个扩展槽里的 ROM 卡。 */
  struct SlotRom {
    bool present{false};
    /** 卡文件名（卡目录里的 .rom 文件）。 */
    std::string file;
    /** 文件内容的 CRC-32。 */
    std::uint32_t crc{0};
    /** 卡的内容，补 $FF 到 32K 的整数倍。 */
    std::vector<std::uint8_t> rom;
  };

  /**
   * @param model 主板型号。
   * @param rom 程序 ROM 的内容，大小必须等于 ROM_SIZE（不含 iNES 文件头）。
   * @param tape 磁带机的信号线：$5100 写位 0 驱动输出，读 $5500 位 2 取输入。
   * @param printer 并口打印机，必须活到主板销毁；为空时没有接打印机：数据丢弃、就绪线读 0。
   * @param disk2 5.25 英寸软驱控制器，必须活到主板销毁；
   *   为空时没有接软驱：$5600-$56FF 读到开放总线。
   * @param cards 扩展槽配置：槽 2、槽 3 里的 ROM 卡（只有 PEC-9388 与 PEC-9588 有扩展槽，其余型号忽略）；
   *   cards.source 用来在读档时把存档里记下的卡换回来。
   * @throws shared::CoreError hardware.invalidArgument：ROM 大小不对，或卡不合格。
   */
  PyramidBoard(Model model, std::vector<std::uint8_t> rom, contracts::hardware::TapeLine& tape, contracts::hardware::ParallelPort* printer = nullptr, logic::hardware::Disk2* disk2 = nullptr,
               const contracts::hardware::SlotCardConfig& cards = {});

  PyramidBoard(const PyramidBoard&) = delete;
  PyramidBoard& operator=(const PyramidBoard&) = delete;

  /** CPU 总线上 $4020-$FFFF 的设备。 */
  contracts::hardware::BusDevice& cpuSide() { return cpuSide_; }
  /** PPU 总线上 $0000-$3EFF 的设备。 */
  contracts::hardware::BusDevice& videoSide() { return videoSide_; }

  /**
   * 复位：寄存器回到 0、程序窗口回到初始状态；上电时存储清零，软复位时存储保持。
   * @param power 是否上电。
   */
  void reset(bool power);

  /* 调试与测试用 */
  [[nodiscard]] Model model() const { return model_; }
  /** 这个型号有扩展槽（PEC-9388 与 PEC-9588）。 */
  [[nodiscard]] bool hasSlots() const { return model_ != Model::Pec586; }
  /** 是 PEC-9588 的系统汉字卡（磁带在 $4016）。 */
  [[nodiscard]] bool systemCard() const { return systemCard_; }
  /** 槽 index + 2 里的卡（index 为 0 或 1）。 */
  [[nodiscard]] const SlotRom& slotCard(std::size_t index) const { return slots_[index]; }
  /** 有卡占着 $8000-$FFFF。 */
  [[nodiscard]] bool cardActive() const { return cardActive_; }
  /** 保护芯片此刻的应答与两个锁存（只有 PEC-9388 有）。 */
  [[nodiscard]] std::uint8_t chipAnswer() const { return chipAnswer_; }
  [[nodiscard]] bool chipBit3() const { return chipBit3_; }
  [[nodiscard]] bool chipBit5() const { return chipBit5_; }
  [[nodiscard]] const std::vector<std::uint8_t>& rom() const { return rom_; }
  [[nodiscard]] const std::array<std::uint8_t, BOOT_IMAGE_SIZE>& bootImage() const { return bootImage_; }
  [[nodiscard]] const std::vector<std::uint8_t>& workRam() const { return workRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& workRam() { return workRam_; }
  [[nodiscard]] const std::vector<std::uint8_t>& characterRam() const { return characterRam_; }
  [[nodiscard]] std::vector<std::uint8_t>& characterRam() { return characterRam_; }
  [[nodiscard]] const std::array<std::uint8_t, NAMETABLE_SIZE>& nametable() const { return nametable_; }
  [[nodiscard]] std::array<std::uint8_t, NAMETABLE_SIZE>& nametable() { return nametable_; }
  [[nodiscard]] const std::array<std::uint8_t, REGISTER_COUNT>& registers() const { return registers_; }
  [[nodiscard]] bool textMode() const { return text_.bitmapMode(); }
  /** 打印机就绪：接着打印机且打印机不忙。 */
  [[nodiscard]] bool printerReady() const { return printer_ != nullptr && printer_->busyN(); }
  [[nodiscard]] bool horizontalMirroring() const { return cardActive_ && model_ == Model::Pec9588 ? (registers_[0] & 0x08) == 0 : (registers_[0] & MIRROR_MASK) == MIRROR_MASK; }
  /** CPU 地址当前对应的存储位置。 */
  [[nodiscard]] CpuLocation locate(std::uint16_t address) const;
  /** PPU 地址（$0000-$3EFF）当前对应的位置：图案区给字符 RAM 的偏移，名称表给显存偏移。 */
  [[nodiscard]] std::size_t locateVideo(std::uint16_t address, bool& isPattern) const;

  /** 存档：工作 RAM、字符 RAM、名称表显存、寄存器、程序窗口与汉字模式电路；ROM 与启动映像不存。 */
  void saveState(contracts::hardware::StateWriter& out) const;
  void loadState(contracts::hardware::StateReader& in);

 private:
  /** 位 3 与位 4 同时为 1 时名称表水平镜像。 */
  static constexpr std::uint8_t MIRROR_MASK = 0x18;

  /** 程序窗口里的一个 8K 页指向 ROM、启动映像、扩展槽的卡或开放总线的哪一页。 */
  struct WindowPage {
    bool bootImage{false};
    std::size_t offset{0};
    /** 指向槽 index + 2 里的卡（0 或 1）；-1 表示不是卡。 */
    int card{-1};
    /** 空槽：读开放总线。 */
    bool open{false};
  };

  /** CPU 侧：$4020-$FFFF。 */
  class CpuSide final : public contracts::hardware::BusDevice {
   public:
    explicit CpuSide(PyramidBoard& board) : board_(board) {}
    contracts::hardware::BusRead read(std::uint16_t address) override;
    contracts::hardware::BusRead peek(std::uint16_t address) override;
    void write(std::uint16_t address, std::uint8_t value) override;

   private:
    PyramidBoard& board_;
  };

  /** PPU 侧：图案区与名称表。 */
  class VideoSide final : public contracts::hardware::BusDevice {
   public:
    explicit VideoSide(PyramidBoard& board) : board_(board) {}
    contracts::hardware::BusRead read(std::uint16_t address) override;
    contracts::hardware::BusRead peek(std::uint16_t address) override;
    void write(std::uint16_t address, std::uint8_t value) override;

   private:
    PyramidBoard& board_;
  };

  /** 读 CPU 总线；sideEffects 为 false 时是调试读：不推进磁带机。 */
  contracts::hardware::BusRead readCpu(std::uint16_t address, bool sideEffects);
  void writeCpu(std::uint16_t address, std::uint8_t value);
  /** 按 reg0 重新计算汉字模式与程序窗口。 */
  void applyRegisters();
  void applyWindows9588();
  void applyWindows586();
  /** 把四个窗口设成槽 index + 2 的卡的第 bank 个 32K 页，空槽设成开放总线。 */
  void mapSlot(std::size_t index, std::size_t bank);
  /** 保护芯片：写 $54xx 推进状态机。 */
  void chipWrite(std::uint8_t value);
  /** 读档时按存档记下的卡换卡：与当前不同时从卡文件来源读回，内容的 CRC-32 必须相同。 */
  void restoreSlot(std::size_t index, bool present, const std::string& file, std::uint32_t crc);
  /** 把窗口 first 与 first+1 设成 ROM 的一个 16K 块。 */
  void setRomBlock(std::size_t first, std::size_t block);
  void setRomPage(std::size_t window, std::size_t page);
  void setBootPage(std::size_t window);
  /** 586 的启动映像：从 ROM 每个 16K 块的末尾取两段 1K 拼成。 */
  void buildBootImage();
  [[nodiscard]] std::size_t nametableOffset(std::uint16_t address) const;

  Model model_;
  contracts::hardware::TapeLine& tape_;
  contracts::hardware::ParallelPort* printer_;
  logic::hardware::Disk2* disk2_;
  /** 读档时读卡文件的来源。 */
  std::shared_ptr<const contracts::hardware::CardRomSource> cardSource_;
  /** 是 PEC-9588 的系统汉字卡。 */
  bool systemCard_{false};
  std::array<SlotRom, SLOT_COUNT> slots_{};
  bool cardActive_{false};
  /** 保护芯片的状态：步数、应答、两个锁存。 */
  std::uint8_t chipStep_{0};
  std::uint8_t chipAnswer_{0};
  bool chipBit3_{true};
  bool chipBit5_{true};

  CpuSide cpuSide_{*this};
  VideoSide videoSide_{*this};
  /** 汉字模式的显示电路（位图文字）。 */
  logic::hardware::mapper_chips::BitmapText text_;

  std::vector<std::uint8_t> rom_;
  std::array<std::uint8_t, BOOT_IMAGE_SIZE> bootImage_{};
  std::vector<std::uint8_t> workRam_;
  std::vector<std::uint8_t> characterRam_;
  std::array<std::uint8_t, NAMETABLE_SIZE> nametable_{};

  std::array<std::uint8_t, REGISTER_COUNT> registers_{};
  std::array<WindowPage, WINDOW_COUNT> windows_{};
};

}  /* namespace ember::bootstrap */
