/*
 * ------------------------------------------------------------------------
 * 名称：machine-manager.hpp
 * 说明：机型服务的实现：机型清单、ROM 文件的校验与保存、整机机型开机（把 ROM 交给运行服务装配主机）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：清单里的机型顺序固定；机型的“已支持”以程序里实际有这个主机型号为准（目前 fc、
 *       sb97、sb2000、bbg1、bbg98、pec9588、pec586、yuxing、bung、cec1、apple2 与 apple2plus）；
 *       ROM 是只含程序的纯二进制文件（.rom），大小等于机型的 ROM 容量，不接受带 iNES 文件头的文件；保存时保持文件原样，开机时原样交给主机。
 *       一个机型可以保存多个版本的文件，开机用的是选用的那一个；移除只取消选用，不删文件。
 *       ROM 的版本按内容的 CRC-32 对照已知 ROM 表（known-roms）认出，从目录添加也靠它认出机型。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "contracts/machines/rom-storage.hpp"
#include "contracts/machines/machine-service.hpp"
#include "contracts/runtime/runtime-service.hpp"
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
  contracts::machines::MachinesSetCardResult setCard(const contracts::machines::MachinesSetCardParams& params) override;

  /** 机型当前设置的 ROM（供运行服务在通电与硬复位时换用新 ROM）；机型不需要 ROM 或还没有设置时为空。@throws shared::CoreError machines.romInvalid。 */
  [[nodiscard]] std::optional<contracts::runtime::MachineRom> currentRom(const std::string& machine) const;

 private:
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
    /** 扩展槽数量。 */
    unsigned expansionSlots{0};
    /** 是否有可装的 Z80 卡。 */
    bool z80Card{false};
    /** 是否有可装的汉卡（槽 4，128K 字库卡）。 */
    bool hanziCard{false};
  };

  [[nodiscard]] const Entry& entry(const std::string& id) const;
  [[nodiscard]] contracts::machines::MachineInfo info(const Entry& item) const;
  /** 检查 ROM 文件的大小符合机型（ROM 是不带文件头的纯二进制）；@throws shared::CoreError machines.romInvalid。 */
  static void checkRom(const Entry& item, const std::vector<std::uint8_t>& file);
  /** 机型的 ROM 目录里一个文件的版本：读不出内容或大小不对时用文件名。 */
  [[nodiscard]] std::string labelOf(const Entry& item, const std::string& fileName) const;
  /** 把 ROM 交给运行服务装配主机并开机，带上机型的装卡状态；fixedRom 为 true 时之后通电与硬复位不换用机型保存的 ROM。 */
  contracts::runtime::RuntimeState bootMachine(const Entry& target, std::vector<std::uint8_t> rom, const std::string& label, bool fixedRom, bool powerOn, bool resume);

  std::shared_ptr<contracts::machines::RomStorage> storage_;
  std::shared_ptr<contracts::runtime::RuntimeService> runtime_;
  std::shared_ptr<platform::EventSink> events_;
  std::vector<Entry> entries_;
  /** 每个机型是否已装 Z80 卡（默认不装）。 */
  std::map<std::string, bool> z80Installed_;
  /** 每个机型是否已装汉卡（默认不装）。 */
  std::map<std::string, bool> hanziInstalled_;
};

}  // namespace ember::logic::machines
