/*
 * ------------------------------------------------------------------------
 * 名称：disk2.hpp
 * 说明：5.25 英寸软驱控制器模块（金字塔 PEC-9588 与中华学习机 CEC-I 的软驱接口，
 *       寄存器与苹果 Disk II 的接口相同）：
 *       步进电机四相控制、马达与驱动器选择、读写数据寄存器、写保护检测，以及盘片在读头下按位转动。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：盘片的格式（每道扇区数、磁道数、扇区顺序）由主机型号给的“格式识别函数”按镜像认出，
 *       认不出时按没有盘片处理；
 *       模块与总线地址无关，只提供 16 个寄存器（编号 0 到 15，主机型号把它们挂到自己的地址上）：
 *         0 到 7：四个相位的关与开（编号除以 2 是相位，编号为奇数是开）；
 *         8 马达关、9 马达开；10 选驱动器 1、11 选驱动器 2；
 *         12（Q6L）读数据或开始移出、13（Q6H）装入或检测写保护、14（Q7L）读模式、15（Q7H）写模式；
 *       只有偶数编号的寄存器驱动数据线；访问 13（Q6H）检测写保护：锁存器饱和为全 1（写保护）或全 0；
 *       马达停转后锁存器保持现状不动；马达关指令之后马达继续转一段时间才真正停转，
 *       其间再开马达不必等盘片加速；最多接两个驱动器（驱动器 1 与驱动器 2）：马达、数据寄存器与读写状态是
 *       控制器共用的，四相步进、读头位置与盘片各驱动器自己一份，只有选中的驱动器才转、才被步进、才读写，
 *       没有接的驱动器读到杂波、写入被忽略；磁头位置按半个磁道记，
 *       奇数位置读到的是下面那个磁道；写完（离开写模式）后把磁道写回镜像。
 *       读写分两种模型（由盘片格式的 bitRead 标志定，见 disk2-codec.hpp）：
 *       一、苹果机按扇区存放的镜像与 .nib 的读写用半字节索引模型：磁道预先编成整半字节序列
 *       （.nib 直接用镜像里的半字节，不展开成位），读写共用同一个半字节下标作为读头位置；
 *       每次访问数据寄存器（编号 12）：距上次访问超过 40 个周期（按整周期数）时先按“周期差 ÷ 32”
 *       跳过若干个整半字节（盘片转过去了，永远按半字节对齐）；读模式下，距上次完整读不超过
 *       6 个周期时只返回当前半字节的高几位（半字节还没移完，程序用它判盘片在转），
 *       否则返回整个半字节，每次完整读后下标加一；写模式下把数据锁存器写到当前下标的半字节，
 *       下标加一；写回时（离开写模式）把半字节序列还原成位序列，解出完好的扇区写回镜像，
 *       .nib 把整道半字节存回；
 *       二、.woz 与金字塔学习机盘（bitRead）的读写用位级时序模型：
 *       磁道是位序列（.woz 按磁道表找，读头在半磁道位置时查四分之一磁道表的第“位置 × 2”项，
 *       表里没有数据的位置读到杂波；其余盘由镜像按需编出，见 disk2-codec.hpp）；
 *       读头下连续 4 个位都是 0 时输出弱位（.woz 约三成概率为 1，其余盘为 0），否则输出窗口里
 *       前一个位；移位寄存器收满最高位为 1 的字节时更新锁存器并保持约 7 微秒（移位器全 0 时延长保持）；
 *       写模式下移位器每个位时间自由移出一位写到读头下，移完后继续写 0 位，装入态（Q6H）写寄存器
 *       把数据并行装进锁存器与移位器但不停止移位；写回时把这个磁道上完好的扇区解出来写回镜像，
 *       .nib 从开始写的位置起读出半字节存回（不足整道用 FF 补齐），.woz 把位反向填回（位数不变）；
 *       没有盘片（或认不出格式）时读到杂波（半字节模型每次访问一个随机字节，位级模型
 *       每个磁道一圈固定的随机位），写入被忽略，程序里的读盘超时计数才会走完、报出读盘错误。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "contracts/hardware/floppy-drive.hpp"
#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/scheduler-state.hpp"
#include "logic/hardware/disk2/disk2-codec.hpp"

namespace ember::logic::hardware {

/** 5.25 英寸软驱控制器。 */
class Disk2 final : public contracts::hardware::EventListener {
 public:
  /** 寄存器个数。 */
  static constexpr unsigned REGISTER_COUNT = 16;
  /** 读头最多能走到的位置（半个磁道为单位）：格式化要写到磁道号 40。 */
  static constexpr unsigned MAX_HALF_TRACK = 2 * disk2::TRACK_COUNT;

  /**
   * @param scheduler 调度器：时间来自它，马达延迟停转用它的事件。
   * @param ticksPerBit 盘片上一个位占的主时钟周期数。
   * @param motorOffDelay 马达关指令之后到真正停转的主时钟周期数（约一秒）。
   * @param chooser 从镜像认出盘片格式的函数，必须一直有效。
   */
  Disk2(contracts::hardware::Scheduler& scheduler, double ticksPerBit, contracts::hardware::MasterTime motorOffDelay, disk2::FormatChooser chooser);

  Disk2(const Disk2&) = delete;
  Disk2& operator=(const Disk2&) = delete;

  /** 接上驱动器 index（0 是驱动器 1，1 是驱动器 2）；空指针表示没有。驱动器必须活到本对象销毁。 */
  void attachDrive(contracts::hardware::FloppyDrive* drive, unsigned index = 0);

  /**
   * 复位：相位、读写状态、马达回到初始值；上电时读头也回到 0 道。
   * @param power 是否上电。
   */
  void reset(bool power);

  /**
   * 读寄存器（有副作用：改变读写状态）。
   * @param registerNumber 寄存器编号（0 到 15）。
   * @return 寄存器驱动的数据；奇数编号的寄存器不驱动数据线，返回空。
   */
  std::optional<std::uint8_t> read(unsigned registerNumber);

  /** 写寄存器：改变读写状态；写模式下还会装入数据寄存器。 */
  void write(unsigned registerNumber, std::uint8_t value);

  // 调试与测试用（读头与磁道是当前选中的驱动器的）
  [[nodiscard]] bool motorOn() const { return motorOn_; }
  [[nodiscard]] unsigned halfTrack() const { return unit().halfTrack; }
  [[nodiscard]] unsigned track() const { return unit().halfTrack / 2; }
  [[nodiscard]] bool writeMode() const { return q7_; }
  [[nodiscard]] bool loadMode() const { return q6_; }
  [[nodiscard]] std::uint8_t phases() const { return magnets_; }

  // EventListener
  void onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) override;

  /**
   * 存档：马达与相位、读写状态、每个驱动器的读头与盘片转到的位置。盘片的内容不存（它在软驱里），
   * 编好的磁道也不存（读档后从镜像重编）。
   * @throws shared::CoreError hardware.stateUnsupported：正在写盘（写到一半的磁道还没有写回镜像）。
   */
  void saveState(contracts::hardware::StateWriter& out) const;

  /** 读档：调度器的时钟已经恢复、残留事件已清空之后调用。 */
  void loadState(contracts::hardware::StateReader& in);

 private:
  /** 访问一个寄存器：先让盘片转到此刻，再改状态，最后按状态给出读到的值。 */
  std::optional<std::uint8_t> access(unsigned registerNumber, bool isWrite, std::uint8_t value);
  /** 相位 phase（0 到 3）变成 on，选中的驱动器的读头按磁铁的吸引移动。 */
  void setPhase(unsigned phase, bool on);
  /** 马达开着时只让选中的驱动器转，另一个停转。 */
  void updateMotor();
  /** 选中的驱动器的镜像换了（放入、取出、替换）时丢掉已编好的磁道。 */
  void refreshMedia();
  /** 马达在转：马达开着、选中的驱动器接了且存在。 */
  [[nodiscard]] bool spinning() const;
  /** 放着认得出格式的盘片（否则读头读到杂波）。 */
  [[nodiscard]] bool hasDisk() const;
  /** 盘片按写保护处理：驱动器上贴了写保护，或镜像文件头里的锁定标志。 */
  [[nodiscard]] bool writeProtected() const;
  /** 是否用位级模型（.woz 与 bitRead 的金字塔盘）；其余盘用半字节索引模型。 */
  [[nodiscard]] bool bitModel() const;
  /** .woz 磁道上一圈的位（按需编出）；磁道表里没有数据的位置是杂波。 */
  std::vector<std::uint8_t>& trackBits(unsigned index);
  /** 非 .woz 磁道的整半字节序列（按需编出）；磁道号超过镜像的磁道数时是全 0。 */
  std::vector<std::uint8_t>& trackNibbles(unsigned index);
  /** 非 .woz 盘的数据寄存器访问：读模式按半字节转动、读出锁存器、完整读后下标加一；写模式写下标处的半字节。 */
  void nibbleDataAccess();
  /** 读头当前位置对应的磁道缓存下标：.woz 按半磁道位置，其余按磁道号。 */
  [[nodiscard]] unsigned ringIndex() const;
  /** .woz 镜像里读头位置（半磁道为单位）对应的磁道；没有数据时为空。 */
  [[nodiscard]] const disk2::WozTrack* wozTrackAt(unsigned halfTrack) const;
  /** 让盘片从上次处理到的位转到此刻：读模式下读出半字节，写模式下把位写到磁道上。 */
  void advance();
  /** 读数据寄存器。 */
  std::uint8_t readData();
  /** 离开写模式：把写过的磁道解码，写回镜像。 */
  void finishWrite();

  contracts::hardware::Scheduler& scheduler_;
  double ticksPerBit_;
  contracts::hardware::MasterTime motorOffDelay_;
  disk2::FormatChooser chooser_;
  contracts::hardware::EventId motorEvent_{contracts::hardware::NO_EVENT};

  /** 能接的驱动器数。 */
  static constexpr unsigned UNIT_COUNT = 2;
  /** 磁道缓存下标的“没有”值。 */
  static constexpr unsigned NO_TRACK = 0xFFFFFFFFU;

  /** 一个驱动器自己的状态：读头位置、盘片、盘片转到的位置、读写进行中的磁道。 */
  struct Unit {
    contracts::hardware::FloppyDrive* drive{nullptr};
    unsigned halfTrack{0};
    /** 当前盘片的格式；没有盘片或认不出时为空。 */
    std::optional<disk2::Format> format;
    /** .woz 镜像的解析结果；不是 .woz 时为空。 */
    std::optional<disk2::WozImage> woz;
    /** 编磁道时依据的镜像：数据指针与大小，变了就重新编。 */
    const std::uint8_t* imageData{nullptr};
    std::size_t imageSize{0};
    bool imageInserted{false};
    /** 编磁道时驱动器的主机一侧改动次数：变了说明镜像被改过，已编好的磁道作废。 */
    std::uint64_t hostChanges{0};
    /** 盘片转到的位序号（从上电起不断增加），读头下的位是它除以一圈位数的余数。 */
    std::int64_t cursor{0};
    /** 已编好的磁道，按磁道缓存下标（.woz 用半磁道位置，其余用磁道号）：位级模型用位，
        半字节模型用整半字节（写直接改在上面，磁道转停时作废重编）。 */
    std::array<std::vector<std::uint8_t>, 2 * disk2::TRACK_COUNT + 1> rings;
    std::array<std::vector<std::uint8_t>, 2 * disk2::TRACK_COUNT + 1> nibbleRings;
    /** 半字节模型：当前半字节下标、下标对应的磁道缓存（换磁道时回到 0）、
        上次访问数据寄存器与上次完整读的时刻（主时钟拍），以及是否已经有过完整读。 */
    std::size_t nibblePos{0};
    unsigned nibbleTrack{NO_TRACK};
    contracts::hardware::MasterTime lastDataAccess{0};
    contracts::hardware::MasterTime lastLatchRead{0};
    bool latchReadValid{false};
    /** 这次写模式里是否已经改写过磁道，写的是哪个磁道缓存（见 ringIndex）；位级模型还记开始写的位置与已写的位数。 */
    bool sessionDirty{false};
    unsigned sessionTrack{0};
    std::size_t sessionStart{0};
    std::size_t sessionBits{0};
  };

  /** 选中的驱动器的状态。 */
  [[nodiscard]] Unit& unit() { return units_[selected_]; }
  [[nodiscard]] const Unit& unit() const { return units_[selected_]; }
  /** 丢掉一个驱动器已编好的磁道与读写进行中的状态。 */
  void dropCaches(Unit& target);
  /** 丢掉全部驱动器的磁道缓存，并清掉共用的移位寄存器状态。 */
  void dropAllCaches();

  std::array<Unit, UNIT_COUNT> units_;
  /** 四个相位线的状态：两个驱动器共用，只有选中的驱动器的步进电机跟着动。 */
  std::uint8_t magnets_{0};
  bool motorOn_{false};
  /** 选中的驱动器：0 是驱动器 1，1 是驱动器 2。 */
  unsigned selected_{0};
  bool q6_{false};
  bool q7_{false};
  /** 数据寄存器：写模式下由程序装入。 */
  std::uint8_t latch_{0};

  /** 读：移位寄存器、数据锁存器（保持到下一个完整字节）、锁存保持剩余的微秒数与读头位窗口。 */
  unsigned readShift_{0};
  std::uint8_t readLatch_{0};
  int latchDelay_{0};
  std::uint8_t headWindow_{0};
  /** 弱位的伪随机状态（只有 .woz 盘用）。 */
  std::uint32_t weakState_{0x2545F491U};
  /** 写：自由移出的移位寄存器（移完后为 0，继续写 0 位）。 */
  std::uint8_t shiftReg_{0};
};

}  // namespace ember::logic::hardware
