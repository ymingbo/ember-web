/*
 * ------------------------------------------------------------------------
 * 名称：device-service.hpp
 * 说明：devices 模块的服务接口：读取与替换设备的接入设置、列出系统里可用的声音设备，以及给其他模块查询磁带机是否接入了物理设备。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：数据类型由 schema/devices.schema.json 生成到 generated/；请求层与 media 模块只经本接口使用 devices 模块；可在任意线程调用。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>

#include "contracts/devices/generated/devices.hpp"
#include "contracts/hardware/tape-deck.hpp"

namespace ember::contracts::devices {

/** 磁带机的声音输入录成文件的状态。 */
struct TapeCaptureState {
  /** 声音输入此刻是否已经打开（接在通电的主机上，设备也打得开）；没打开时不能开始录。 */
  bool inputOpen{false};
  /** 是否正在录。 */
  bool recording{false};
  /** 正在录时已经录下的时长（秒）。 */
  double seconds{0};
};

/** 设备接入服务。 */
class DeviceService {
 public:
  virtual ~DeviceService() = default;

  /** 接入设置与当前状态。 */
  [[nodiscard]] virtual DevicesGetAttachmentsResult getAttachments() = 0;

  /**
   * 整体替换磁带机的接入设置：校验、保存、立即切换，发 devices.attachmentsChanged；内容没有变化时什么也不做。
   * @throws shared::CoreError devices.invalidAttachment。
   */
  virtual DevicesSetAttachmentResult setAttachment(const DevicesSetAttachmentParams& params) = 0;

  /**
   * 列出系统里此刻可用的声音设备（每次都重新枚举）。
   * @throws shared::CoreError devices.enumerationFailed。
   */
  [[nodiscard]] virtual DevicesListResult list(const DevicesListParams& params) = 0;

  /** 磁带机是否接入了物理设备；media 模块据此拒绝磁带机的虚拟专用请求。 */
  [[nodiscard]] virtual bool tapePhysical() = 0;

  /** 声音输入录成文件的状态。 */
  [[nodiscard]] virtual TapeCaptureState tapeCapture() = 0;

  /**
   * 开始把磁带机的声音输入原样录成文件；声音输入没有打开或已经在录时返回 false。
   * @param sink 录音的去向。
   */
  virtual bool startTapeCapture(std::unique_ptr<hardware::TapeCaptureSink> sink) = 0;

  /**
   * 停止录音并把文件写完；没有在录时没有效果。
   * @throws shared::CoreError media.saveFailed（文件写不完）。
   */
  virtual void stopTapeCapture() = 0;
};

}  // namespace ember::contracts::devices
