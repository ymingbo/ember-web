/*
 * ------------------------------------------------------------------------
 * 名称：hardware-catalog.cpp
 * 说明：组装根：设备目录的实现，按类型名在两张登记表里查找设备，见 hardware-catalog.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：增加设备时写好设备的检查与创建函数，在对应的登记表里加一行（含特性），不改下面的查找流程。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/hardware-catalog.hpp"

#include <algorithm>
#include <iterator>

#include "bootstrap/hardware/devices/disk2.hpp"
#include "bootstrap/hardware/devices/fdc-upd765.hpp"
#include "bootstrap/hardware/devices/keyboard-bung.hpp"
#include "bootstrap/hardware/devices/keyboard-fc.hpp"
#include "bootstrap/hardware/devices/keyboard-pyramid.hpp"
#include "bootstrap/hardware/devices/keyboard-subor.hpp"
#include "bootstrap/hardware/devices/keyboard-xt.hpp"
#include "bootstrap/hardware/devices/mouse-bung.hpp"
#include "bootstrap/hardware/devices/mouse-ps2.hpp"
#include "bootstrap/hardware/devices/mouse-subor24.hpp"
#include "bootstrap/hardware/devices/mouse-yuxing.hpp"
#include "bootstrap/hardware/devices/printer-parallel.hpp"
#include "bootstrap/hardware/devices/printer-status-line.hpp"
#include "bootstrap/hardware/devices/speech-lpc.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

/**
 * 设备的特性：键盘、鼠标、用到打印机的设备（并口与状态线）、
 * 其他；插在手柄插座上的设备由它自己的 padSocket() 给出。
 */
constexpr hw::DeviceTraits KEYBOARD{true, false, false};
constexpr hw::DeviceTraits MOUSE{false, true, false};
constexpr hw::DeviceTraits PRINTER{false, false, true};
constexpr hw::DeviceTraits PLAIN{false, false, false};

/** 输入口设备的登记表项：类型名、特性、声明检查、创建。 */
struct PortEntry {
  std::string_view type;
  hw::DeviceTraits traits;
  std::string (*check)(const hw::HardwareDevice&);
  std::unique_ptr<hw::PortDevice> (*create)(const hw::HardwareDevice&, const hw::DeviceEnvironment&);
};

/** 卡带地址范围内的设备的登记表项：类型名、特性、声明检查、创建。 */
struct BusEntry {
  std::string_view type;
  hw::DeviceTraits traits;
  std::string (*check)(const hw::HardwareDevice&);
  std::unique_ptr<hw::CartridgeDevice> (*create)(const hw::HardwareDevice&, const hw::DeviceEnvironment&);
};

/** 输入口设备登记表。 */
constexpr PortEntry PORT_ENTRIES[] = {
    {"keyboard-subor", KEYBOARD, checkKeyboardSubor, createKeyboardSubor},
    {"keyboard-fc", KEYBOARD, checkKeyboardFc, createKeyboardFc},
    {"keyboard-pyramid", KEYBOARD, checkKeyboardPyramid, createKeyboardPyramid},
    {"keyboard-xt", KEYBOARD, checkKeyboardXt, createKeyboardXt},
    {"mouse-subor24", MOUSE, checkMouseSubor24, createMouseSubor24},
    {"mouse-ps2", MOUSE, checkMousePs2, createMousePs2},
    {"mouse-yuxing", MOUSE, checkMouseYuxing, createMouseYuxing},
    {"printer-status-line", PRINTER, checkPrinterStatusLine, createPrinterStatusLine},
};

/** 卡带地址范围内的设备登记表。 */
constexpr BusEntry BUS_ENTRIES[] = {
    {"speech-lpc", PLAIN, checkSpeechLpc, createSpeechLpc},
    {"fdc-upd765", PLAIN, checkFdcUpd765, createFdcUpd765},
    {"disk2", PLAIN, checkDisk2, createDisk2},
    {"printer-parallel", PRINTER, checkPrinterParallel, createPrinterParallel},
    {"keyboard-bung", KEYBOARD, checkKeyboardBung, createKeyboardBung},
    {"mouse-bung", MOUSE, checkMouseBung, createMouseBung},
};

/** 在登记表里按类型名查找，没有返回 nullptr。 */
template <typename Entry, std::size_t Count>
const Entry* findEntry(const Entry (&entries)[Count], std::string_view type) {
  const auto found = std::find_if(std::begin(entries), std::end(entries),
                                  [&](const Entry& entry) { return entry.type == type; });
  return found == std::end(entries) ? nullptr : &*found;
}

/** 先做各类设备共同的检查（只有键盘能写键位表），再交给设备自己的检查。 */
template <typename Entry>
std::string checkWith(const Entry& entry, const hw::HardwareDevice& spec) {
  if (!entry.traits.keyboard && !spec.keymap.empty()) return spec.type + " 不是键盘，不能写键位表";
  return entry.check(spec);
}

}  /* namespace */

/** 在角色对应的登记表里查类型名。 */
bool StandardHardwareCatalog::knows(hw::DeviceRole role, std::string_view type) const {
  return role == hw::DeviceRole::Port ? findEntry(PORT_ENTRIES, type) != nullptr
                                      : findEntry(BUS_ENTRIES, type) != nullptr;
}

/** 登记表里写的特性；没有这种设备时全为 false。 */
hw::DeviceTraits StandardHardwareCatalog::traits(hw::DeviceRole role, std::string_view type) const {
  if (role == hw::DeviceRole::Port) {
    const PortEntry* entry = findEntry(PORT_ENTRIES, type);
    return entry != nullptr ? entry->traits : PLAIN;
  }
  const BusEntry* entry = findEntry(BUS_ENTRIES, type);
  return entry != nullptr ? entry->traits : PLAIN;
}

/** 先找到类型，再做各类设备共同的检查与设备自己的检查；没有这种设备时返回说明。 */
std::string StandardHardwareCatalog::check(hw::DeviceRole role, const hw::HardwareDevice& spec) const {
  if (role == hw::DeviceRole::Port) {
    const PortEntry* entry = findEntry(PORT_ENTRIES, spec.type);
    return entry != nullptr ? checkWith(*entry, spec) : "没有这种输入口设备：" + spec.type;
  }
  const BusEntry* entry = findEntry(BUS_ENTRIES, spec.type);
  return entry != nullptr ? checkWith(*entry, spec) : "没有这种卡带地址范围内的设备：" + spec.type;
}

/** 按输入口设备登记表创建；没有这种设备时抛出 hardware.deviceUnknown。 */
std::unique_ptr<hw::PortDevice> StandardHardwareCatalog::createPort(const hw::HardwareDevice& spec,
                                                                    const hw::DeviceEnvironment& environment) const {
  const PortEntry* entry = findEntry(PORT_ENTRIES, spec.type);
  if (entry == nullptr) throw shared::CoreError(hw::ERROR_DEVICE_UNKNOWN, "没有这种输入口设备：" + spec.type);
  return entry->create(spec, environment);
}

/** 按卡带地址范围内的设备登记表创建；没有这种设备时抛出 hardware.deviceUnknown。 */
std::unique_ptr<hw::CartridgeDevice> StandardHardwareCatalog::createBus(const hw::HardwareDevice& spec,
                                                                        const hw::DeviceEnvironment& environment) const {
  const BusEntry* entry = findEntry(BUS_ENTRIES, spec.type);
  if (entry == nullptr) throw shared::CoreError(hw::ERROR_DEVICE_UNKNOWN, "没有这种卡带地址范围内的设备：" + spec.type);
  return entry->create(spec, environment);
}

}  /* namespace ember::bootstrap::hardware */
