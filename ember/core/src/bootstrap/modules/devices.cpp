/*
 * ------------------------------------------------------------------------
 * 名称：devices.cpp
 * 说明：设备接入模块的登记：创建接入设置的文件存取（config/devices.json）与系统声音设备目录、设备接入服务，把保存的接入设置交给磁带机，登记 devices.* 请求。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：取用 runtime 模块提供的运行服务与磁带机的实时接入接口，须排在 runtime 之后；media 模块取用本模块的设备接入服务，须排在本模块之后；
 *       核心停止时先清除磁带机上的“打开设备的办法”，再停模拟线程。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/modules/devices.hpp"

#include <memory>

#include "contracts/devices/device-service.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "contracts/runtime/runtime-service.hpp"
#include "infra/devices/json-attachment-store.hpp"
#include "infra/devices/platform-audio-device-catalog.hpp"
#include "logic/devices/device-manager.hpp"
#include "requests/devices/devices-requests.hpp"

namespace ember::bootstrap {

void registerDevices(ModuleRegistry& registry) {
  auto store = std::make_shared<infra::devices::JsonAttachmentStore>(registry.userDataPath / "config" / "devices.json", registry.errors);
  auto audio = std::make_shared<infra::devices::PlatformAudioDeviceCatalog>();
  auto service = std::make_shared<logic::devices::DeviceManager>(store, audio, registry.services.require<contracts::hardware::TapeLiveControl>(), registry.services.require<contracts::runtime::RuntimeService>(),
                                                                 registry.events, registry.errors);
  registry.services.provide<contracts::devices::DeviceService>(service);
  requests::devices::addDevicesRequests(registry.requests, service);
  service->start();
  // 后登记的先停：本模块排在运行模块之后，所以核心停止时先关闭声音设备，再停模拟线程。
  registry.stopHandlers.push_back([service] { service->shutdown(); });
}

}  // namespace ember::bootstrap
