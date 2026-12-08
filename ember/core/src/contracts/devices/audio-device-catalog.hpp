/*
 * ------------------------------------------------------------------------
 * 名称：audio-device-catalog.hpp
 * 说明：devices 契约：系统声音设备的目录。列出可用的声音输入与声音输出设备，按标识打开成磁带机的实时输入来源与实时输出去向。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：实现在 infra/devices，用系统的声音接口；列出设备可能要几十毫秒，调用方不能在模拟线程上调用 inputs 与 outputs；
 *       openInput 与 openOutput 由磁带机在模拟线程上调用（主机通电或接入设置变化时），失败时返回空指针并在 failure 里给出原因。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "contracts/hardware/tape-deck.hpp"

namespace ember::contracts::devices {

/** 系统里的一个声音设备。 */
struct AudioEndpointInfo {
  /** 设备标识，同一个设备每次列出都相同。 */
  std::string id;
  /** 设备名称，取系统里显示的名字。 */
  std::string name;
  /** 是否是系统默认的设备。 */
  bool isDefault{false};
  /** 设备此刻能不能用：false 是系统里已禁用或没有插入的设备，可以选中保存，启用或插上后自动接上。 */
  bool available{true};
  /** 当前系统用不了这个设备的原因（如“需要 Windows 11”）；空表示没有，只是已禁用或没有插入。 */
  std::string unavailableReason;
};

/** 声音设备目录。 */
class AudioDeviceCatalog {
 public:
  virtual ~AudioDeviceCatalog() = default;

  /**
   * 列出声音输入设备：集成声卡、USB 声卡等全部已启用的设备，再加上已禁用或没有插入的设备（available 为 false）。
   * @param failure 失败时写入原因；失败时返回空表。
   */
  [[nodiscard]] virtual std::vector<AudioEndpointInfo> inputs(std::string& failure) = 0;

  /** 列出可用的声音输出设备，其余同 inputs。 */
  [[nodiscard]] virtual std::vector<AudioEndpointInfo> outputs(std::string& failure) = 0;

  /**
   * 打开一个声音输入设备，作为磁带机的来源（96 kHz、16 位、左右交错）。
   * @param id 设备标识。
   * @param failure 失败时写入原因。
   * @return 成功返回来源，设备不在或打不开时返回空指针。
   */
  [[nodiscard]] virtual std::unique_ptr<hardware::TapeSource> openInput(const std::string& id, std::string& failure) = 0;

  /**
   * 打开一个声音输出设备，作为磁带机的去向（32 kHz、单声道、16 位）。
   * @param id 设备标识。
   * @param failure 失败时写入原因。
   * @return 成功返回去向，设备不在或打不开时返回空指针。
   */
  [[nodiscard]] virtual std::unique_ptr<hardware::TapeSink> openOutput(const std::string& id, std::string& failure) = 0;
};

}  // namespace ember::contracts::devices
