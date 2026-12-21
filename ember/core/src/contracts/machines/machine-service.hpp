/*
 * ------------------------------------------------------------------------
 * 名称：machine-service.hpp
 * 说明：machines 模块的服务接口：机型清单、添加与移除 ROM、整机机型开机。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：数据类型由 schema/machines.schema.json 生成到 generated/；请求层只经本接口使用 machines 模块。
 * ------------------------------------------------------------------------
 */

#pragma once

#include "contracts/machines/generated/machines.hpp"

namespace ember::contracts::machines {

/** 机型服务。 */
class MachineService {
 public:
  virtual ~MachineService() = default;

  /**
   * 机型清单，顺序固定为 fc、sb97、sb2000、bbg1、bbg98、
   * pec9588、pec9388、pec586、yuxingc、yuxingd、yuxing98、yuxingf、bung、bt686、cec1、cece、cec2000、apple2、apple2plus、apple2e、apple2ee。
   */
  [[nodiscard]] virtual MachinesListResult list() const = 0;

  /**
   * 读取并检查 ROM 文件，保存进机型的 ROM 目录并设为机型当前使用的 ROM，目录里的其他版本保留；成功后发 machines.changed。
   * @throws shared::CoreError machines.* 的错误，见 schema/machines.schema.json。
   */
  virtual MachinesSetRomResult setRom(const MachinesSetRomParams& params) = 0;

  /**
   * 读取目录里的 .rom 文件，按内容认出各是哪个机型的 ROM，认出的全部保存进对应机型的 ROM 目录；还没有当前 ROM 的机型选用其中文件名排在最前的一个，已有的保持不变，认不出的文件跳过；机型有文件保存时发 machines.changed。
   * @throws shared::CoreError machines.fileNotFound、machines.fileUnreadable、machines.romAccessFailed。
   */
  virtual MachinesSetRomsResult setRoms(const MachinesSetRomsParams& params) = 0;

  /**
   * 机型的 ROM 目录里的全部 ROM 版本，按文件名排序。
   * @throws shared::CoreError machines.notFound、machines.romNotNeeded、machines.romAccessFailed。
   */
  [[nodiscard]] virtual MachinesListRomsResult listRoms(const MachinesListRomsParams& params) const = 0;

  /**
   * 把机型 ROM 目录里已有的一个版本设为当前使用的 ROM；选择变化后发 machines.changed。
   * @throws shared::CoreError machines.notFound、machines.romNotNeeded、machines.unsupported、machines.romFileNotFound、machines.romInvalid、machines.romAccessFailed。
   */
  virtual MachinesSelectRomResult selectRom(const MachinesSelectRomParams& params) = 0;

  /**
   * 取消机型当前使用的 ROM，目录里的文件都保留；没有当前 ROM 时没有效果；取消时发 machines.changed。
   * @throws shared::CoreError machines.notFound、machines.romNotNeeded、machines.romAccessFailed。
   */
  virtual MachinesRemoveRomResult removeRom(const MachinesRemoveRomParams& params) = 0;

  /**
   * 整机机型开机：读入已保存的 ROM，按机型记住的扩展槽位装配主机，替换已有的卡带与主机；失败时原有的保持不变。
   * @throws shared::CoreError machines.* 的错误，以及 runtime.hostUnsupported。
   */
  virtual MachinesBootResult boot(const MachinesBootParams& params) = 0;

  /**
   * 用指定路径的 ROM 文件让整机机型开机：只读取文件，不保存、不改机型选用的 ROM；之后通电与硬复位也一直用这个文件的内容。
   * @throws shared::CoreError machines.notFound、machines.cartridgeRequired、machines.unsupported、machines.fileNotFound、machines.fileUnreadable、machines.romInvalid，以及 runtime.hostUnsupported。
   */
  virtual MachinesBootWithRomResult bootWithRom(const MachinesBootWithRomParams& params) = 0;

  /**
   * 机型的扩展槽：每个槽插着的卡与能插进去的卡（内置卡与卡目录里的 ROM 卡）。
   * @throws shared::CoreError machines.notFound、machines.romAccessFailed。
   */
  [[nodiscard]] virtual MachinesListSlotsResult listSlots(const MachinesListSlotsParams& params) const = 0;

  /**
   * 把一张卡插进一个槽（槽里原来的卡被取下，卡在别的槽里时从那里取下），记住槽位供下次开机沿用；成功后发 machines.changed。
   * @throws shared::CoreError machines.notFound、machines.noSuchSlot、machines.cardNotAllowed、machines.cardFileMissing、machines.romAccessFailed。
   */
  virtual MachinesInsertCardResult insertCard(const MachinesInsertCardParams& params) = 0;

  /**
   * 把 ROM 卡文件复制进机型的卡目录（同名覆盖）并插进指定的槽；成功后发 machines.changed。
   * @throws shared::CoreError machines.notFound、machines.noSuchSlot、machines.cardNotAllowed、machines.fileNotFound、machines.fileUnreadable、machines.cardFileInvalid、machines.romAccessFailed。
   */
  virtual MachinesImportCardRomResult importCardRom(const MachinesImportCardRomParams& params) = 0;

  /**
   * 拔出一个槽里的卡，卡目录里的文件保留；槽是空的时没有效果；成功后发 machines.changed。
   * @throws shared::CoreError machines.notFound、machines.noSuchSlot、machines.romAccessFailed。
   */
  virtual MachinesRemoveCardResult removeCard(const MachinesRemoveCardParams& params) = 0;

  /**
   * 机型的端口：每个端口现在接着的设备（机型记住的接法，没有记住时是默认接法）与能接的设备。
   * @throws shared::CoreError machines.notFound、machines.romAccessFailed。
   */
  [[nodiscard]] virtual MachinesListPortsResult listPorts(const MachinesListPortsParams& params) const = 0;

  /**
   * 换一个端口接的设备：记住机型的接法，正在运行这个机型时立即让主机接上新设备；成功后发 machines.portsChanged。
   * @throws shared::CoreError machines.notFound、machines.noSuchPort、machines.portDeviceNotAllowed、machines.romAccessFailed。
   */
  virtual MachinesSetPortDeviceResult setPortDevice(const MachinesSetPortDeviceParams& params) = 0;
};

}  // namespace ember::contracts::machines
