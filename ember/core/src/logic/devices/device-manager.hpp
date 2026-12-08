/*
 * ------------------------------------------------------------------------
 * 名称：device-manager.hpp
 * 说明：设备接入服务的实现：保存磁带机的接入设置，按设置把磁带机的实时输入与实时输出接到电脑的声音设备，列出可用的声音设备，设备重新出现时自动接上。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：接入设置的读写经存取接口（config/devices.json），设置变化后在模拟线程上交给磁带机（磁带机接在通电的主机上时马上打开设备，没有通电时等主机通电再打开）；
 *       磁带机在模拟线程上调用“打开设备的办法”，打开失败时记下，设备状态里的 connected 为 false；
 *       枚举系统的声音设备可能要几十毫秒，只在请求线程上做，结果缓存 PRESENCE_TTL，用来给状态里的 connected 与自动接上用；
 *       所选的设备从没有变成有时，重新应用一次设置（设备重新出现后自动接上，不退回虚拟）；
 *       核心停止前 shutdown 清除磁带机上的“打开设备的办法”（它们引用本对象）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "contracts/devices/attachment-store.hpp"
#include "contracts/devices/audio-device-catalog.hpp"
#include "contracts/devices/device-service.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "contracts/runtime/runtime-service.hpp"
#include "platform/events/event-sink.hpp"
#include "platform/logging/error-log.hpp"

namespace ember::logic::devices {

/** 设备接入服务。 */
class DeviceManager final : public contracts::devices::DeviceService {
 public:
  /** 系统设备列表缓存的有效时间：状态里的 connected 在这段时间内不重新枚举。 */
  static constexpr std::chrono::milliseconds PRESENCE_TTL{1000};

  /**
   * @param store 接入设置的存取。
   * @param audio 声音设备目录。
   * @param deck 磁带机的实时接入接口。
   * @param runtime 运行服务：磁带机的设置在模拟线程上进行。
   * @param events 事件发布；为空时不发事件。
   * @param errors 错误日志；为空时不记录。
   * @param now 取当前时刻的函数，用来判断设备列表缓存是否过期；为空时用系统的单调时钟。
   */
  DeviceManager(std::shared_ptr<contracts::devices::AttachmentStore> store, std::shared_ptr<contracts::devices::AudioDeviceCatalog> audio, std::shared_ptr<contracts::hardware::TapeLiveControl> deck,
                std::shared_ptr<contracts::runtime::RuntimeService> runtime, std::shared_ptr<platform::EventSink> events, std::shared_ptr<platform::ErrorLog> errors = nullptr,
                std::function<std::chrono::steady_clock::time_point()> now = nullptr);
  ~DeviceManager() override;

  DeviceManager(const DeviceManager&) = delete;
  DeviceManager& operator=(const DeviceManager&) = delete;

  /** 读出保存的设置并交给磁带机；核心启动时调用一次。 */
  void start();

  /** 清除磁带机上的“打开设备的办法”并关闭已经打开的设备；在运行服务停止之前调用，可重复调用。 */
  void shutdown();

  [[nodiscard]] contracts::devices::DevicesGetAttachmentsResult getAttachments() override;
  contracts::devices::DevicesSetAttachmentResult setAttachment(const contracts::devices::DevicesSetAttachmentParams& params) override;
  [[nodiscard]] contracts::devices::DevicesListResult list(const contracts::devices::DevicesListParams& params) override;
  [[nodiscard]] bool tapePhysical() override;
  [[nodiscard]] contracts::devices::TapeCaptureState tapeCapture() override;
  bool startTapeCapture(std::unique_ptr<contracts::hardware::TapeCaptureSink> sink) override;
  void stopTapeCapture() override;

 private:
  /** 系统里此刻有哪些声音设备（缓存）。 */
  struct Presence {
    bool valid{false};
    std::chrono::steady_clock::time_point at;
    std::set<std::string> inputs;
    std::set<std::string> outputs;
  };

  /** 把设置交给磁带机（在模拟线程上）。 */
  void apply();
  /** 缓存过期时重新枚举系统的声音设备；调用方不能持有锁。 */
  void refreshPresence();
  /** 由设置与缓存算出接入设置与状态；调用方持有锁。 */
  [[nodiscard]] contracts::devices::TapeAttachment describe() const;
  void announce(const contracts::devices::TapeAttachment& tape);
  void logError(const std::string& code, const std::string& message, const std::string& reason, const std::string& device) const;

  std::shared_ptr<contracts::devices::AttachmentStore> store_;
  std::shared_ptr<contracts::devices::AudioDeviceCatalog> audio_;
  std::shared_ptr<contracts::hardware::TapeLiveControl> deck_;
  std::shared_ptr<contracts::runtime::RuntimeService> runtime_;
  std::shared_ptr<platform::EventSink> events_;
  std::shared_ptr<platform::ErrorLog> errors_;
  std::function<std::chrono::steady_clock::time_point()> now_;

  mutable std::mutex mutex_;
  contracts::devices::TapeAttachmentSetting setting_;
  Presence presence_;
  /** 最近一次打开声音设备是否失败（在模拟线程上写）。 */
  std::atomic<bool> inputOpenFailed_{false};
  std::atomic<bool> outputOpenFailed_{false};
  /** 上一次交给磁带机的是不是物理接入：从虚拟切到物理时才停止虚拟磁带机。 */
  std::atomic<bool> appliedPhysical_{false};
  std::atomic<bool> stopped_{false};
};

}  // namespace ember::logic::devices
