/*
 * ------------------------------------------------------------------------
 * 名称：mapper-chip.hpp
 * 说明：由插件创建的卡带（mapper 芯片加存储芯片）：按清单创建存储区、窗口与译码表，
 *       响应卡槽上的 CPU 侧与 PPU 侧访问，在寄存器访问时回调脚本，或按清单的声明由宿主直接处理。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：窗口译码在宿主侧完成：每个卡槽地址预先对应到窗口或寄存器，
 *       访问时只查表，不为每次访问调用脚本；
 *       寄存器优先于窗口（落在寄存器范围内的读写交给脚本或声明，
 *       窗口不再处理）；窗口越过存储区末尾时按存储区容量回绕（镜像）；
 *       声明式的寄存器、查表与磁带计时在宿主里直接执行，不进脚本；
 *       查表的表项由脚本的 tables 函数计算一次后按索引缓存；
 *       脚本出错时记下错误并停止调用脚本，之后的访问按开放总线处理（见 mapper-cartridge.hpp）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/button-input.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/cartridge.hpp"
#include "contracts/hardware/irq-output.hpp"
#include "contracts/hardware/irq-line.hpp"
#include "contracts/hardware/mapper-circuit.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "contracts/mappers/cartridge-image.hpp"
#include "contracts/hardware/mapper-circuit-catalog.hpp"
#include "contracts/mappers/mapper-cartridge.hpp"
#include "infra/mappers/loaded-plugin.hpp"
#include "infra/mappers/script-runtime.hpp"
#include "infra/mappers/storage-block.hpp"
#include "contracts/hardware/cartridge-host.hpp"
#include "contracts/hardware/cartridge-device.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::infra::mappers {

using ::ember::i18n::tr;

/** ctx.random 的固定种子。 */
inline constexpr std::uint32_t RANDOM_SEED = 0x2545F491U;

/** 一个插件创建的卡带。 */
class MapperChip final : public contracts::mappers::MapperCartridge, private ScriptBindings, private contracts::hardware::EventListener {
 public:
  /**
   * @param plugin 插件，卡带持有它的引用计数。
   * @param image 卡带映像，数据被复制。
   * @param irq 主机卡槽上的 IRQ 引脚，必须活到卡带销毁。
   * @param pads 主机上的手柄口，脚本经 ctx.pad 设置按键，必须活到卡带销毁。
   * @param limits 脚本的执行限制。
   * @param circuits 电路目录，清单引用了电路时必须给出，
   *   必须活到创建完成（创建出的电路归卡带所有）。
   * @param declared 匹配到的硬件声明：其中的设备由主机创建并持有，
   *   卡带经 pads.cartridgeDevice 按标识取用，
   *   卡带地址范围内的设备按其路由处理读写；空表示没有声明（试创建时）。
   * @throws shared::CoreError mappers.invalidPackage：脚本无法加载或没有导出清单声明的函数、
   *   引用了主机里没有的电路或设备；mappers.limitExceeded：加载脚本时超限。
   */
  MapperChip(std::shared_ptr<const LoadedPlugin> plugin, const contracts::mappers::CartridgeImage& image, contracts::hardware::IrqOutput& irq, contracts::hardware::CartridgeHost& pads,
             ScriptLimits limits = {}, const contracts::hardware::CircuitCatalog* circuits = nullptr, const contracts::hardware::CartridgeHardware* declared = nullptr);
  ~MapperChip() override;

  MapperChip(const MapperChip&) = delete;
  MapperChip& operator=(const MapperChip&) = delete;

  /* Cartridge */
  contracts::hardware::BusDevice& cpuSide() override { return cpuSide_; }
  contracts::hardware::BusDevice& ppuSide() override { return ppuSide_; }
  [[nodiscard]] contracts::hardware::CiramControl ciramControl(std::uint16_t ppuAddress) const override;
  void reset(bool power) override;
  void input(const contracts::hardware::InputEvent& event) override;
  [[nodiscard]] bool watchesVideoAddress() const override { return !circuits_.empty() || (script_ != nullptr && script_->hasA12()); }
  void onVideoAddress(std::uint16_t ppuAddress) override;

  /**
   * 存档与读档：RAM 类存储区的内容、窗口的页号与状态、已声明的状态值、
   * 名称表连法、IRQ 来源、计时、随机数、按键与手柄掩码、
   * 各电路的状态与磁带数据线上的比较器；设备由主机持有，设备的状态随主机存，不在这里。
   */
  void saveState(contracts::hardware::StateWriter& out) const override;
  void loadState(contracts::hardware::StateReader& in) override;

  /* MapperCartridge */
  [[nodiscard]] const std::string& pluginId() const override { return plugin_->manifest.id; }
  [[nodiscard]] std::vector<contracts::mappers::StorageSummary> storageList() const override;
  [[nodiscard]] const contracts::hardware::StorageRegion* storage(std::string_view id) const override;
  bool pokeStorage(std::string_view id, std::size_t offset, std::uint8_t value) override;
  bool patchStorage(std::string_view id, std::size_t offset, std::uint8_t value) override;
  [[nodiscard]] std::optional<std::uint32_t> state(std::string_view name) const override;
  [[nodiscard]] std::vector<std::string> stateNames() const override;
  [[nodiscard]] std::optional<contracts::mappers::ScriptFailure> failure() const override { return failure_; }
  [[nodiscard]] std::vector<std::string> scriptLog() const override { return log_; }
  [[nodiscard]] contracts::mappers::AddressInfo describeAddress(bool ppu, std::uint16_t address) const override;

 private:
  /** 窗口：地址范围映射到存储区里的一段，起点由脚本经 setBank、setOffset 改变。 */
  struct Window {
    std::uint16_t first{0};
    std::uint32_t size{0};
    StorageBlock* storage{nullptr};
    std::size_t offset{0};
    bool mapped{true};
    bool writable{false};
    /** 清单声明的访问权限，上电复位时恢复。 */
    bool initialWritable{false};
    /** 这个窗口可以切换到的全部存储区（含当前绑定的）。 */
    std::vector<StorageBlock*> choices;
    /** 清单声明的初始存储区。 */
    StorageBlock* initialStorage{nullptr};
    InitialKind initialKind{InitialKind::First};
    std::int64_t initialBank{0};
  };

  /** 译码表的一项：这个地址由哪个窗口响应，是否处理寄存器（脚本或宿主的声明）。 */
  struct Slot {
    std::int16_t window{-1};
    /** 寄存器声明的下标，对应 registers_。 */
    std::int16_t reg{-1};
    bool readRegister{false};
    bool writeRegister{false};
    /** 卡带地址范围内的设备（对应 busSlots_）；不是设备的地址为 -1。 */
    std::int16_t bus{-1};
  };

  /** 卡带地址范围内的一个设备：主机持有的设备，以及地址到寄存器名的路由。 */
  struct BusSlot {
    contracts::hardware::CartridgeDevice* device{nullptr};
    std::vector<contracts::hardware::RegisterRoute> routes;
  };

  /** 查表索引的一个来源（已把状态名解析成下标）。 */
  struct TableSource {
    IndexFrom from{IndexFrom::State};
    std::size_t state{0};
    unsigned shift{0};
    unsigned bits{0};
  };

  /** 查表：索引来源、表项位宽，以及按索引缓存的脚本计算结果。 */
  struct Table {
    std::string id;
    std::vector<TableSource> sources;
    std::uint32_t valueMask{0};
    std::vector<std::uint32_t> values;
    std::vector<std::uint8_t> known;
  };

  /** 寄存器声明里的状态名、窗口标识、表标识解析成下标后的样子。 */
  struct ResolvedRegister {
    struct Bank {
      std::size_t window{0};
      unsigned shift{0};
      unsigned mask{0};
    };
    ReadKind readKind{ReadKind::None};
    std::uint8_t readValue{0};
    std::size_t readState{0};
    bool releaseIrq{false};
    bool writeScript{false};
    /** 写入转给的电路下标。 */
    std::optional<std::size_t> circuit;
    std::optional<std::size_t> writeState;
    std::vector<Bank> banks;
    std::optional<std::size_t> table;
    std::size_t into{0};
  };

  class Side final : public contracts::hardware::BusDevice {
   public:
    Side(MapperChip& owner, bool ppu) : owner_(owner), ppu_(ppu) {}
    contracts::hardware::BusRead read(std::uint16_t address) override;
    void write(std::uint16_t address, std::uint8_t value) override;
    contracts::hardware::BusRead peek(std::uint16_t address) override;

   private:
    MapperChip& owner_;
    bool ppu_;
  };

  /** 一个电路读显存时的取数口：卡带的名称表、图案 ROM 与这个电路接线里的图案 RAM。 */
  class CircuitVideo final : public contracts::hardware::VideoSource {
   public:
    CircuitVideo(const MapperChip& owner, const StorageBlock* patternRam) : owner_(owner), patternRam_(patternRam) {}
    [[nodiscard]] std::uint8_t nametable(std::uint16_t address) const override;
    [[nodiscard]] std::uint8_t characterRom(std::size_t offset) const override;
    [[nodiscard]] std::uint8_t characterRam(std::size_t offset) const override;

   private:
    /** 卡带。 */
    const MapperChip& owner_;
    /** 电路接线里的图案 RAM；没有接时为空。 */
    const StorageBlock* patternRam_;
  };

  /* ScriptBindings */
  void windowSetBank(std::size_t window, std::int64_t bank) override;
  void windowSetOffset(std::size_t window, std::int64_t offset) override;
  void windowUnmap(std::size_t window) override;
  [[nodiscard]] std::size_t windowBankCount(std::size_t window) const override;
  void windowSelect(std::size_t window, std::size_t storage, std::int64_t bank) override;
  void windowSetAccess(std::size_t window, bool writable) override { windows_.at(window).writable = writable; }
  void busConflictSet(bool enabled) override { busConflict_ = enabled; }
  [[nodiscard]] std::optional<std::uint8_t> cpuPeek(std::uint16_t address) override;
  std::uint32_t randomBelow(std::uint32_t max) override;
  void nametableSet(std::string_view mode) override;
  void nametableMap(std::size_t slot, std::string_view source, std::int64_t bank) override;
  void irqAssert() override { mixer_.set(scriptIrq_, true); }
  void irqRelease() override { mixer_.set(scriptIrq_, false); }
  [[nodiscard]] std::size_t storageSize(std::size_t storage) const override { return storages_.at(storage)->size(); }
  std::uint8_t storageRead(std::size_t storage, std::int64_t offset) override;
  bool storageWrite(std::size_t storage, std::int64_t offset, std::uint8_t value) override;
  [[nodiscard]] std::uint32_t stateGet(std::size_t state) const override { return stateValues_.at(state); }
  void stateSet(std::size_t state, std::uint32_t value) override { stateValues_.at(state) = value & stateMasks_.at(state); }
  void log(std::string_view message) override;
  [[nodiscard]] bool keyDown(std::string_view code) const override { return heldKeys_.contains(std::string(code)); }
  void padSet(std::size_t port, std::string_view button, bool down) override;
  void padRelease(std::size_t port) override;
  [[nodiscard]] bool tapeLevel() override;
  void tapeSetComparator(std::int16_t low, std::int16_t high, bool invert) override;
  std::uint8_t deviceRead(std::size_t device, std::string_view registerName, bool sideEffects) override;
  void deviceWrite(std::size_t device, std::string_view registerName, std::uint8_t value) override;
  [[nodiscard]] std::uint32_t deviceGet(std::size_t device, std::string_view name) override;
  void deviceReset(std::size_t device) override;
  [[nodiscard]] std::uint64_t cycle() override;
  void timerAfter(std::string_view name, std::int64_t cycles) override;
  void timerCancel(std::string_view name) override;
  void circuitWrite(std::size_t circuit, std::uint16_t address, std::uint8_t value) override;
  [[nodiscard]] std::uint32_t circuitGet(std::size_t circuit, std::string_view name) override;
  [[nodiscard]] std::uint32_t circuitBank(std::size_t circuit, bool character, std::uint16_t address) override;

  /* EventListener */
  void onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) override;

  /** 取消全部还在等待的计时（复位与销毁时）。 */
  void cancelTimers();

  [[nodiscard]] contracts::hardware::BusRead readBus(bool ppu, std::uint16_t address);
  [[nodiscard]] contracts::hardware::BusRead peekBus(bool ppu, std::uint16_t address) const;
  void writeBus(bool ppu, std::uint16_t address, std::uint8_t value);
  /** 读卡带地址范围内的设备：按路由找到寄存器名，没有路由的地址不驱动数据线。 */
  [[nodiscard]] contracts::hardware::BusRead readBusDevice(std::int16_t index, std::uint16_t address, bool sideEffects) const;
  /** 写卡带地址范围内的设备。 */
  void writeBusDevice(std::int16_t index, std::uint16_t address, std::uint8_t value) const;
  /** 读寄存器：脚本回调，或按声明由宿主直接回答。 */
  [[nodiscard]] contracts::hardware::BusRead readRegister(bool ppu, std::uint16_t address, std::int16_t index);
  /** 写寄存器：脚本回调，或按声明由宿主直接执行（存状态、切 bank、查表）。 */
  void writeRegister(bool ppu, std::uint16_t address, std::uint8_t value, std::int16_t index);
  /** 查表：按索引来源拼出索引，命中缓存直接返回，否则调脚本计算一次并缓存；脚本失败时返回空。 */
  [[nodiscard]] std::optional<std::uint32_t> lookup(std::size_t table, std::uint16_t address, std::uint8_t value);
  /** 磁带数据线翻转：先做清单声明的边沿计时，再通知脚本。 */
  void onTapeEdge(bool level, std::uint32_t units);
  /** 声明的设备发生了事件：回调脚本的 onDevice。 */
  void onDeviceEvent(std::size_t device, std::string_view event);
  /** 复位时执行清单声明的部分：写了 initial 的状态回到初值、边沿计时撤销 IRQ、设置比较器。 */
  void applyDeclaredReset();
  [[nodiscard]] contracts::hardware::BusRead readWindow(const Window& window, std::uint16_t address) const;
  void writeWindow(const Window& window, std::uint16_t address, std::uint8_t value) const;
  void applyInitial(Window& window) const;
  void powerCycle();

  /** 执行一次脚本回调；出错时记下错误、停止以后的回调并返回 false。 */
  template <typename Call>
  bool runScript(Call&& call);

  std::shared_ptr<const LoadedPlugin> plugin_;
  contracts::hardware::CartridgeHost& pads_;
  /**
   * 主机上的磁带机数据线；没有磁带机时为空。
   * 脚本导出 onTapeEdge 时卡带在它上面挂了边沿通知，销毁时摘掉。
   */
  contracts::hardware::TapeLine* tape_{nullptr};
  bool tapeListening_{false};
  /** 现在设在磁带机数据线上的比较器（清单声明的或脚本设的），存档要带上它。 */
  contracts::hardware::TapeComparator tapeComparator_{};
  /** 主机的调度器与 CPU 时钟域；主机没有调度器时为空，ctx.cycle 与 ctx.timer 报错。 */
  contracts::hardware::Scheduler* scheduler_{nullptr};
  contracts::hardware::ClockDomain cpuClock_{};
  /** ctx.timer 的计时：按名字各占一项，事件的标记是下标。 */
  struct TimerSlot {
    std::string name;
    contracts::hardware::EventId event{contracts::hardware::NO_EVENT};
  };
  std::vector<TimerSlot> timers_;

  /** 卡带上的 IRQ 线混合：脚本与各电路各自是一个来源，任一来源有效就拉低主机卡槽上的 IRQ 引脚。 */
  class IrqMixer final : public contracts::hardware::IrqLine {
   public:
    explicit IrqMixer(contracts::hardware::IrqOutput& output) : output_(output) {}
    contracts::hardware::SignalSource addSource() override {
      sources_.push_back(false);
      return static_cast<contracts::hardware::SignalSource>(sources_.size() - 1);
    }
    void set(contracts::hardware::SignalSource source, bool active) override {
      if (sources_.at(source) == active) return;
      sources_[source] = active;
      output_.set(this->active());
    }
    [[nodiscard]] bool active() const override { return std::find(sources_.begin(), sources_.end(), true) != sources_.end(); }
    /** 全部来源回到无效，并把引脚拉高。 */
    void clear() {
      sources_.assign(sources_.size(), false);
      output_.set(false);
    }

    /** 存档：各来源的电平（引脚的电平在主机的 IRQ 线状态里，不在这里重新设置）。 */
    void saveState(contracts::hardware::StateWriter& out) const {
      out.u32(static_cast<std::uint32_t>(sources_.size()));
      for (const bool source : sources_) out.boolean(source);
    }

    void loadState(contracts::hardware::StateReader& in) {
      if (in.u32() != sources_.size()) throw contracts::hardware::StateReader::corrupt(tr("卡带的 IRQ 来源数量与存档不同"));
      for (std::size_t index = 0; index < sources_.size(); ++index) sources_[index] = in.boolean();
    }

   private:
    contracts::hardware::IrqOutput& output_;
    std::vector<bool> sources_;
  };

  /** 一个电路及清单里的接线（窗口标识已解析成下标）。 */
  struct CircuitSlot {
    std::string id;
    std::unique_ptr<contracts::hardware::MapperCircuit> circuit;
    std::vector<std::size_t> prgWindows;
    std::vector<std::size_t> chrWindows;
    bool mirroring{false};
    std::optional<std::size_t> ramWindow;
    /** 接线里的图案 RAM；没有接时为空。 */
    const StorageBlock* patternRam{nullptr};
  };

  /** 按电路改写或回答 PPU 读图案表；电路不回答时返回空，address 改成改写后的地址。 */
  [[nodiscard]] std::optional<std::uint8_t> readCircuitVideo(std::uint16_t& address) const;

  /** 把写入交给电路并按接线设置窗口。 */
  void writeCircuit(std::size_t index, std::uint16_t address, std::uint8_t value);
  /** 按电路当前的页号、镜像与 RAM 保护位设置已接线的窗口与名称表。 */
  void applyCircuitWire(const CircuitSlot& slot);
  [[nodiscard]] static std::optional<std::uint32_t> circuitValue(const CircuitSlot& slot, std::string_view name);

  IrqMixer mixer_;
  contracts::hardware::SignalSource scriptIrq_{0};
  std::vector<CircuitSlot> circuits_;
  /** 有电路改写 PPU 读图案表的地址。 */
  bool remapsVideo_{false};
  /** 有电路直接决定 PPU 读图案表得到的字节。 */
  bool readsVideo_{false};
  /** 图案 ROM（清单里来源为文件图案区的只读存储区），没有时为空。 */
  StorageBlock* characterRom_{nullptr};
  /** 卡带地址范围内的设备，下标对应译码表项的 bus。 */
  std::vector<BusSlot> busSlots_;
  /**
   * 清单 hardware 声明的全部设备（先输入口设备，后卡带地址范围内的设备），下标即脚本里的设备号。
   */
  std::vector<contracts::hardware::CartridgeDevice*> declaredDevices_;
  /**
   * declaredDevices_ 里各设备在清单里的标识；脚本导出 onDevice 时卡带在设备上挂了事件通知，
   * 设备由主机持有、比卡带活得久，销毁时要摘掉。
   */
  std::vector<std::string> declaredDeviceIds_;
  bool deviceListening_{false};
  /** 给脚本的 A12 上升沿滤波：A12 的当前电平与先前连续为低的显存访问次数。 */
  bool a12High_{false};
  unsigned a12LowAccesses_{0};
  /** 各手柄口当前按下的按键掩码，由脚本设置。 */
  std::vector<std::uint8_t> padMasks_;
  /** 现在按着的物理键（KeyboardEvent.code）。 */
  std::set<std::string> heldKeys_;
  std::vector<std::unique_ptr<StorageBlock>> storages_;
  std::vector<Window> windows_;
  std::vector<Slot> cpuSlots_;
  std::vector<Slot> ppuSlots_;
  std::vector<std::uint32_t> stateValues_;
  std::vector<std::uint32_t> stateMasks_;
  std::vector<ResolvedRegister> registers_;
  std::vector<Table> tables_;
  /** 清单声明的磁带边沿计时的两个状态下标；没有声明时 timerSamples_ 为空。 */
  std::optional<std::size_t> timerSamples_;
  std::size_t timerTicks_{0};
  NametableMode nametable_{NametableMode::Horizontal};
  NametableMode initialNametable_{NametableMode::Horizontal};
  /** custom 名称表的四个 1K 槽：映射到主板显存的某一页，或卡带存储区的某个 1K 页。 */
  struct NametableSlot {
    StorageBlock* storage{nullptr};
    std::size_t bank{0};
    bool ciramPage1{false};
  };
  std::array<NametableSlot, 4> customSlots_{};
  /** 卡带自己响应的名称表地址（四屏或 custom 映射到存储区的槽）：读出或开放总线。 */
  [[nodiscard]] contracts::hardware::BusRead readOwnNametable(std::uint16_t address) const;
  void writeOwnNametable(std::uint16_t address, std::uint8_t value);
  /** 寄存器写入是否做总线冲突；每次复位回到清单的初始值，脚本可以改。 */
  bool busConflict_{false};
  /** ctx.random 的状态（xorshift32），上电复位回到固定种子。 */
  std::uint32_t randomState_{RANDOM_SEED};
  /** 四屏时卡带自带的名称表显存。 */
  std::array<std::uint8_t, 4096> ownNametable_{};
  std::optional<contracts::mappers::ScriptFailure> failure_;
  std::vector<std::string> log_;
  Side cpuSide_;
  Side ppuSide_;
  /** 脚本运行时；声明在最后，最先销毁（它持有 *this 作为宿主对象的实现）。 */
  std::unique_ptr<ScriptRuntime> script_;
};

}  /* namespace ember::infra::mappers */
