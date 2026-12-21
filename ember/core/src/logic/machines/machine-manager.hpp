/*
 * ------------------------------------------------------------------------
 * 名称：machine-manager.hpp
 * 说明：机型服务的实现：机型清单、ROM 文件的校验与保存、整机机型开机（把 ROM 交给运行服务装配主机）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：清单里的机型顺序固定；机型的“已支持”以程序里实际有这个主机型号为准（目前 fc、
 *       sb97、sb2000、bbg1、bbg98、pec9588、pec586、yuxingc、yuxingd、yuxing98、yuxingf、bung、cec1、cece、cec2000、apple2、apple2plus、apple2e 与 apple2ee）；
 *       ROM 是只含程序的纯二进制文件（.rom），大小等于机型的 ROM 容量，不接受带 iNES 文件头的文件；保存时保持文件原样，开机时原样交给主机。
 *       一个机型可以保存多个版本的文件，开机用的是选用的那一个；移除只取消选用，不删文件。
 *       ROM 的版本按内容的 CRC-32 对照已知 ROM 表（known-roms）认出，从目录添加也靠它认出机型；
 *       中华学习机的文件后面接了字库（320KB）时，整个文件认不出就再按前面的 64KB 程序部分认。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "contracts/hardware/port-devices.hpp"
#include "contracts/hardware/slot-cards.hpp"
#include "contracts/machines/rom-storage.hpp"
#include "contracts/machines/machine-service.hpp"
#include "contracts/runtime/runtime-service.hpp"
#include "logic/machines/known-roms.hpp"
#include "platform/events/event-sink.hpp"

namespace ember::logic::machines {

/** 机型服务。 */
class MachineManager final : public contracts::machines::MachineService {
 public:
  MachineManager(std::shared_ptr<contracts::machines::RomStorage> storage, std::shared_ptr<contracts::runtime::RuntimeService> runtime, std::shared_ptr<platform::EventSink> events);

  [[nodiscard]] contracts::machines::MachinesListResult list() const override;
  contracts::machines::MachinesSetRomResult setRom(const contracts::machines::MachinesSetRomParams& params) override;
  contracts::machines::MachinesSetRomsResult setRoms(const contracts::machines::MachinesSetRomsParams& params) override;
  [[nodiscard]] contracts::machines::MachinesListRomsResult listRoms(const contracts::machines::MachinesListRomsParams& params) const override;
  contracts::machines::MachinesSelectRomResult selectRom(const contracts::machines::MachinesSelectRomParams& params) override;
  contracts::machines::MachinesRemoveRomResult removeRom(const contracts::machines::MachinesRemoveRomParams& params) override;
  contracts::machines::MachinesBootResult boot(const contracts::machines::MachinesBootParams& params) override;
  contracts::machines::MachinesBootWithRomResult bootWithRom(const contracts::machines::MachinesBootWithRomParams& params) override;
  contracts::machines::MachinesListSlotsResult listSlots(const contracts::machines::MachinesListSlotsParams& params) const override;
  contracts::machines::MachinesInsertCardResult insertCard(const contracts::machines::MachinesInsertCardParams& params) override;
  contracts::machines::MachinesImportCardRomResult importCardRom(const contracts::machines::MachinesImportCardRomParams& params) override;
  contracts::machines::MachinesRemoveCardResult removeCard(const contracts::machines::MachinesRemoveCardParams& params) override;
  [[nodiscard]] contracts::machines::MachinesListPortsResult listPorts(const contracts::machines::MachinesListPortsParams& params) const override;
  contracts::machines::MachinesSetPortDeviceResult setPortDevice(const contracts::machines::MachinesSetPortDeviceParams& params) override;

  /** 机型当前设置的 ROM（供运行服务在通电与硬复位时换用新 ROM）；机型不需要 ROM 或还没有设置时为空。@throws shared::CoreError machines.romInvalid。 */
  [[nodiscard]] std::optional<contracts::runtime::MachineRom> currentRom(const std::string& machine) const;

  /**
   * 删除各机型 ROM 目录里机型已不再支持的 ROM（升级后机型的 ROM 要求变了，先前保存的版本不再合格，如金字塔 PEC-9588 原来的程序卡 ROM）；
   * 被删的是选用的 ROM 时，改选剩下的第一个合格版本；单个机型读写失败时跳过它。返回删除的文件数。
   */
  std::size_t removeUnsupportedRoms();

 private:
  /** 一个扩展槽可以插的卡。 */
  struct SlotDef {
    /** 可插的内置卡的标识。 */
    std::vector<std::string> cards{};
    /** 是否还接受卡目录里的 ROM 卡。 */
    bool romCards{false};
  };

  /** 默认槽位里的一张内置卡。 */
  struct DefaultCard {
    unsigned slot;
    std::string card;
  };

  /** 清单里的一个机型：有哪些端口、端口能接什么。 */
  struct PortDef {
    /** 端口名（contracts/hardware/port-devices.hpp 的 PORT_*）。 */
    std::string port;
    /** 能接的设备（DEVICE_*），第一项是默认接法；只有一项时不能换。 */
    std::vector<std::string> choices;
    /** 不为空时，只有插着这张内置卡这个端口才有（苹果类与中华学习机的并口在打印卡上）。 */
    std::string requiresCard{};
    /** 不为空时，这个端口接着打印机就占用这里写的端口（八通的并口打印机占用手柄口 2 的数据线）。 */
    std::string occupiesWithPrinter{};
  };

  /** 清单里的一个机型。 */
  struct Entry {
    std::string id;
    std::string name;
    bool needsRom;
    bool supported;
    /** 需要 ROM 的机型：PRG 的字节数。 */
    std::size_t prgSize;
    /** 可以接在 PRG 后面的可选部分的字节数（中华学习机的汉字字库）；没有时为 0。 */
    std::size_t optionalSize{0};
    /** 扩展槽，下标 0 是槽 1；没有扩展槽的机型为空。 */
    std::vector<SlotDef> slots{};
    /** 是否接有第二个软驱（软驱 B）。 */
    bool secondFloppy{false};
    /** 没有记住槽位时的默认槽位：内置卡插在哪个槽。 */
    std::vector<DefaultCard> defaultCards{};
    /** 不为空时，这个机型只接受整个 ROM 文件的 CRC-32 在其中的 ROM。 */
    std::vector<std::uint32_t> requiredCrcs{};
    /** slots 里第一个槽的槽号：金字塔没有槽 1（槽 1 是主卡），从 2 起。 */
    unsigned firstSlot{1};
    /** 端口（没有端口的机型为空）。 */
    std::vector<PortDef> ports{};
  };

  /** 开机的结果：运行状态，以及文件不在卡目录里、按空槽开机的 ROM 卡。 */
  struct BootOutcome {
    contracts::runtime::RuntimeState state;
    std::vector<contracts::machines::MissingCard> missingCards;
  };

  [[nodiscard]] const Entry& entry(const std::string& id) const;
  /** 机型清单，顺序固定。 */
  [[nodiscard]] static std::vector<Entry> makeEntries();
  [[nodiscard]] contracts::machines::MachineInfo info(const Entry& item) const;
  /** 检查 ROM 文件的大小符合机型（ROM 是不带文件头的纯二进制）；@throws shared::CoreError machines.romInvalid。 */
  static void checkRom(const Entry& item, const std::vector<std::uint8_t>& file);
  /** 机型的 ROM 目录里一个文件的版本：读不出内容或大小不对时用文件名。 */
  [[nodiscard]] std::string labelOf(const Entry& item, const std::string& fileName) const;
  /** 按文件内容认出属于哪个机型、是哪个版本：先认整个文件，再认“程序部分后面接了可选部分”的文件前面的程序部分。 */
  [[nodiscard]] std::optional<KnownRom> identify(const std::vector<std::uint8_t>& file) const;
  /** 把 ROM 交给运行服务装配主机并开机，带上机型记住的扩展槽位；fixedRom 为 true 时之后通电与硬复位不换用机型保存的 ROM。 */
  BootOutcome bootMachine(const Entry& target, std::vector<std::uint8_t> rom, const std::string& label, bool fixedRom, bool powerOn, bool resume);

  /** 机型当前的槽位：记住的，没有记住时是默认的；ROM 卡只有文件名，没有内容。 */
  [[nodiscard]] std::vector<contracts::hardware::SlotCard> cardsOf(const Entry& item) const;
  /** 机型的扩展槽与每个槽里的卡、能插的卡。@throws shared::CoreError machines.romAccessFailed。 */
  [[nodiscard]] std::vector<contracts::machines::SlotInfo> slotsOf(const Entry& item) const;
  /** 槽 slot 必须是机型的扩展槽；@throws shared::CoreError machines.noSuchSlot。 */
  static const SlotDef& slotOf(const Entry& item, std::int64_t slot);
  /** 把一张卡放进槽：槽里原来的卡与这张卡在别的槽里的位置都清空；记住槽位并发 machines.changed。 */
  void place(const Entry& item, contracts::hardware::SlotCard card);

  /** 机型记住的端口接法：没有记住的端口用默认接法；只列机型有的端口（不论现在是否可用）。 */
  [[nodiscard]] contracts::hardware::PortConfig portConfigOf(const Entry& item) const;
  /** 机型的端口与每个端口现在接的设备、能接的设备。 */
  [[nodiscard]] std::vector<contracts::machines::PortInfo> portsOf(const Entry& item) const;
  /** 端口现在是否可用：端口在打印卡上时要插着打印卡。 */
  [[nodiscard]] bool portAvailable(const Entry& item, const PortDef& port) const;
  /** 端口表。 */
  [[nodiscard]] static std::vector<PortDef> makePorts(const std::string& id);

  std::shared_ptr<contracts::machines::RomStorage> storage_;
  std::shared_ptr<contracts::runtime::RuntimeService> runtime_;
  std::shared_ptr<platform::EventSink> events_;
  std::vector<Entry> entries_;
  /** 每个机型记住的槽位（只有改过槽位的机型有记录，没有记录时用默认槽位）。 */
  std::map<std::string, std::vector<contracts::hardware::SlotCard>> slotCards_;
  /** 每个机型记住的端口接法（只有换过设备的机型有记录，没有记录时用默认接法）。 */
  /** 每个机型记着的端口配置；正在运行的机型读端口配置时会从运行服务同步过来，所以是 mutable。 */
  mutable std::map<std::string, contracts::hardware::PortConfig> portDevices_;
};

}  // namespace ember::logic::machines
