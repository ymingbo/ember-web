/*
 * ------------------------------------------------------------------------
 * 名称：audio-endpoints.cpp
 * 说明：已禁用或没有插入的声音端点的枚举实现（Windows 的 MMDevice 接口）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "platform/audio/audio-endpoints.hpp"

#if defined(_WIN32)
#include <windows.h>
// 定义 mmdeviceapi 与属性键里的 GUID，只在这一个文件里定义
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propidl.h>

#include <string>
#include <utility>

#include "platform/audio/miniaudio-device-id.hpp"
#endif

namespace ember::platform {

#if defined(_WIN32)

namespace {

/** 端点标识转成与 miniaudio 一致的文字；含非 ASCII 字符时没有对应的标识，返回空串。 */
std::string endpointIdText(const wchar_t* id) {
  std::string text = std::string(ma_get_backend_name(ma_backend_wasapi)) + ':';
  bool any = false;
  for (const wchar_t* unit = id; *unit != 0; ++unit) {
    if (*unit > 0x7F) return {};
    text.push_back(static_cast<char>(*unit));
    any = true;
  }
  return any ? text : std::string();
}

std::string toUtf8(const wchar_t* text) {
  const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1) return {};
  std::string result(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
  result.pop_back();
  return result;
}

template <typename Interface>
void release(Interface*& pointer) {
  if (pointer != nullptr) {
    pointer->Release();
    pointer = nullptr;
  }
}

/** 按进程回环采集要求的最低系统版本号。 */
constexpr DWORD PROCESS_LOOPBACK_MIN_BUILD = 20348;

}  // namespace

bool processLoopbackSupported() {
  using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
  const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (ntdll == nullptr) return false;
  const auto getVersion = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
  if (getVersion == nullptr) return false;
  OSVERSIONINFOW version{};
  version.dwOSVersionInfoSize = sizeof(version);
  if (getVersion(&version) != 0) return false;
  return version.dwMajorVersion > 10 || (version.dwMajorVersion == 10 && version.dwBuildNumber >= PROCESS_LOOPBACK_MIN_BUILD);
}

unsigned long currentProcessId() { return GetCurrentProcessId(); }

std::vector<AudioDeviceInfo> listInactiveAudioEndpoints(AudioDeviceKind kind) {
  std::vector<AudioDeviceInfo> result;
  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  // 线程已经按别的套间模式初始化过时照常使用；只有这次初始化成功才需要配对的 CoUninitialize
  if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) return result;

  IMMDeviceEnumerator* enumerator = nullptr;
  if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator)))) {
    IMMDeviceCollection* collection = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(kind == AudioDeviceKind::Capture ? eCapture : eRender, DEVICE_STATE_DISABLED | DEVICE_STATE_UNPLUGGED, &collection))) {
      UINT count = 0;
      collection->GetCount(&count);
      for (UINT index = 0; index < count; ++index) {
        IMMDevice* device = nullptr;
        if (FAILED(collection->Item(index, &device))) continue;
        LPWSTR id = nullptr;
        IPropertyStore* properties = nullptr;
        if (SUCCEEDED(device->GetId(&id)) && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
          PROPVARIANT name;
          PropVariantInit(&name);
          if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal != nullptr) {
            AudioDeviceInfo info;
            info.id = endpointIdText(id);
            info.name = toUtf8(name.pwszVal);
            info.available = false;
            if (!info.id.empty() && !info.name.empty()) result.push_back(std::move(info));
          }
          PropVariantClear(&name);
        }
        if (id != nullptr) CoTaskMemFree(id);
        release(properties);
        release(device);
      }
      release(collection);
    }
    release(enumerator);
  }
  if (SUCCEEDED(initialized)) CoUninitialize();
  return result;
}

#else

std::vector<AudioDeviceInfo> listInactiveAudioEndpoints(AudioDeviceKind) { return {}; }

bool processLoopbackSupported() { return false; }

unsigned long currentProcessId() { return 0; }

#endif

}  // namespace ember::platform
