/*
 * ------------------------------------------------------------------------
 * 名称：cartridge-hardware-test.cpp
 * 说明：卡带声明的硬件的测试：设备目录认得的类型、选项检查与创建、
 *       软驱控制器按寄存器名读写并以事件通知中断、语音设备的各种写法、键盘的键位表，
 *       以及经典 FC 主机按声明改制式、创建设备与打印机、把按键与鼠标交给设备、
 *       混入设备的声音、上电与复位时复位设备。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：软驱用真实的驱动器与控制器模块；主机只用 FcMachine，不装卡带；
 *       主机交给设备的事件用只认得类型 spy 的替身目录与替身设备记录。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bootstrap/hardware/hardware-catalog.hpp"
#include "bootstrap/machines/common/floppy-bay.hpp"
#include "bootstrap/machines/fc/fc.hpp"
#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/hardware-catalog.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/media-restorer.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/printer-output.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::FcMachine;
using ember::bootstrap::StandardFloppyBay;
using ember::bootstrap::hardware::StandardHardwareCatalog;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::StandardFloppyDrive;

/** 软驱 A 的主时钟：26,601,712 Hz 时控制器每走一步 64 个主时钟周期。 */
constexpr double FLOPPY_CLOCK_HZ = 26'601'712.0;
constexpr hw::MasterTime FLOPPY_STEP = 64;
/** 设备环境里的每秒帧数（50 Hz 制式）。 */
constexpr double FRAMES_PER_SECOND = 50.0;
/** 没有接打印机的并口。 */
hw::NullParallelPort noPrinter;

hw::HardwareDevice deviceSpec(const std::string& id, const std::string& type) {
  hw::HardwareDevice spec;
  spec.id = id;
  spec.type = type;
  return spec;
}

/** 带路由的卡带地址范围内的设备。 */
hw::HardwareDevice busSpec(const std::string& id, const std::string& type, std::vector<hw::RegisterRoute> routes) {
  hw::HardwareDevice spec = deviceSpec(id, type);
  spec.first = 0x4200;
  spec.last = 0x43FF;
  spec.routes = std::move(routes);
  return spec;
}

/** 软驱 A 与它的接入口。 */
struct Floppy {
  std::shared_ptr<StandardFloppyDrive> drive = std::make_shared<StandardFloppyDrive>();
  StandardFloppyBay bay{drive, nullptr};
};

TEST(HardwareCatalog, KnowsTheRegisteredTypesPerRole) {
  const StandardHardwareCatalog catalog;
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Port, "keyboard-subor"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Port, "keyboard-fc"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Port, "keyboard-pyramid"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Port, "keyboard-xt"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Port, "mouse-subor24"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Port, "mouse-ps2"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Port, "mouse-yuxing"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Port, "printer-status-line"));
  EXPECT_FALSE(catalog.knows(hw::DeviceRole::Port, "keyboard-bbg")) << "步步高键盘是 keyboard-subor 的一种键表";
  EXPECT_FALSE(catalog.knows(hw::DeviceRole::Port, "keyboard-zecheng")) << "泽诚键盘是 keyboard-pyramid 的一种协议";
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Bus, "speech-lpc"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Bus, "fdc-upd765"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Bus, "keyboard-bung"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Bus, "mouse-bung"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Bus, "disk2"));
  EXPECT_TRUE(catalog.knows(hw::DeviceRole::Bus, "printer-parallel"));
  EXPECT_FALSE(catalog.knows(hw::DeviceRole::Bus, "keyboard-subor")) << "键盘只能接在输入口上";
  EXPECT_FALSE(catalog.knows(hw::DeviceRole::Port, "fdc-upd765")) << "软驱控制器只能接在卡带地址范围内";
  EXPECT_FALSE(catalog.knows(hw::DeviceRole::Bus, "nothing"));
}

TEST(HardwareCatalog, EveryTypePassesTheCheckWithoutOptionsAndCanBeCreated) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  Floppy floppy;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, &floppy.bay, noPrinter};
  for (const char* type : {"keyboard-subor", "keyboard-fc", "keyboard-pyramid", "keyboard-xt", "mouse-subor24", "mouse-ps2",
                           "mouse-yuxing", "printer-status-line"}) {
    EXPECT_EQ(catalog.check(hw::DeviceRole::Port, deviceSpec("device", type)), "") << type;
    EXPECT_NE(catalog.createPort(deviceSpec("device", type), environment), nullptr) << type;
  }
  for (const char* type : {"speech-lpc", "fdc-upd765", "disk2", "printer-parallel", "keyboard-bung", "mouse-bung"}) {
    EXPECT_EQ(catalog.check(hw::DeviceRole::Bus, deviceSpec("device", type)), "") << type;
    EXPECT_NE(catalog.createBus(deviceSpec("device", type), environment), nullptr) << type;
  }
}

/** 一个选项的一个取值与检查应当的结果。 */
struct OptionCase {
  hw::DeviceRole role;
  const char* type;
  const char* name;
  hw::OptionValue value;
  bool accepted;
};

TEST(HardwareCatalog, EveryOptionAcceptsItsValuesAndRejectsOthers) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  Floppy floppy;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, &floppy.bay, noPrinter};
  using Role = hw::DeviceRole;
  const OptionCase cases[] = {
      {Role::Port, "keyboard-subor", "keys", std::string("bbg"), true},
      {Role::Port, "keyboard-subor", "keys", std::string("mars"), false},
      {Role::Port, "keyboard-subor", "layout", std::string("reduced"), true},
      {Role::Port, "keyboard-subor", "layout", std::string("extended"), true},
      {Role::Port, "keyboard-subor", "layout", std::string("bt686"), true},
      {Role::Port, "keyboard-subor", "layout", std::string("mars"), false},
      {Role::Port, "keyboard-subor", "altAtEnd", true, true},
      {Role::Port, "keyboard-subor", "altAtEnd", std::int64_t{1}, false},
      {Role::Port, "keyboard-pyramid", "protocol", std::string("zecheng"), true},
      {Role::Port, "keyboard-pyramid", "protocol", std::string("kingwon"), true},
      {Role::Port, "keyboard-pyramid", "protocol", std::string("mars"), false},
      {Role::Port, "keyboard-xt", "layout", std::string("full"), false},
      {Role::Port, "mouse-subor24", "invertCounts", true, true},
      {Role::Port, "mouse-subor24", "port", std::int64_t{2}, true},
      {Role::Port, "mouse-subor24", "port", std::int64_t{3}, false},
      {Role::Port, "mouse-ps2", "xFirst", true, true},
      {Role::Port, "mouse-ps2", "xFirst", std::string("yes"), false},
      {Role::Port, "mouse-ps2", "speedPercent", std::int64_t{180}, true},
      {Role::Port, "mouse-ps2", "speedPercent", std::int64_t{5}, false},
      {Role::Port, "mouse-ps2", "speedPercent", true, false},
      {Role::Port, "mouse-yuxing", "port", std::int64_t{2}, true},
      {Role::Port, "mouse-yuxing", "port", std::int64_t{3}, false},      {Role::Port, "printer-status-line", "bit", std::int64_t{7}, true},
      {Role::Port, "printer-status-line", "bit", std::int64_t{8}, false},
      {Role::Port, "printer-status-line", "signal", std::string("ack"), true},
      {Role::Port, "printer-status-line", "signal", std::string("mars"), false},
      {Role::Port, "printer-status-line", "invert", true, true},
      {Role::Bus, "speech-lpc", "variant", std::string("lingtong"), true},
      {Role::Bus, "speech-lpc", "variant", std::string("bung"), true},
      {Role::Bus, "disk2", "format", std::string("pyramid"), true},
      {Role::Bus, "disk2", "format", std::string("mars"), false},
      {Role::Bus, "printer-parallel", "port", std::int64_t{1}, false},
      {Role::Bus, "keyboard-bung", "layout", std::string("full"), false},
      {Role::Bus, "mouse-bung", "xFirst", true, false},
  };
  for (const OptionCase& item : cases) {
    hw::HardwareDevice spec = deviceSpec("device", item.type);
    spec.options[item.name] = item.value;
    const std::string problem = catalog.check(item.role, spec);
    EXPECT_EQ(problem.empty(), item.accepted) << item.type << " " << item.name << "：" << problem;
    if (!item.accepted) continue;
    if (item.role == Role::Port) EXPECT_NE(catalog.createPort(spec, environment), nullptr) << item.type << " " << item.name;
    else EXPECT_NE(catalog.createBus(spec, environment), nullptr) << item.type << " " << item.name;
  }
}

TEST(HardwareCatalog, TheSpeechDeviceNamesTheWaysOfWritingTheChip) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};
  hw::HardwareDevice spec = deviceSpec("speech", "speech-lpc");
  spec.options["variant"] = std::string("subor");
  const std::unique_ptr<hw::CartridgeDevice> subor = catalog.createBus(spec, environment);
  subor->reset(true);
  EXPECT_EQ(subor->readRegister("ready", true), 0x40) << "缓冲有空位时位 6 为 1";
  subor->writeRegister("nibble", 0x0A);
  subor->writeRegister("nibble", 0x00);
  subor->writeRegister("nibble", 0x00);
  subor->writeRegister("nibble", 0x00);
  EXPECT_EQ(subor->state("playing"), 1U) << "半字节两个一组拼成命令字节 $0A 与一个数据字节";
  subor->writeRegister("reset", 0);
  EXPECT_EQ(subor->state("playing"), 0U);

  spec.options["variant"] = std::string("bung");
  const std::unique_ptr<hw::CartridgeDevice> bung = catalog.createBus(spec, environment);
  bung->reset(true);
  bung->writeRegister("pe", 0x5A);
  bung->writeRegister("pe", 0x55);
  EXPECT_EQ(bung->state("pending"), 1U) << "$5x 送半字节";
  bung->writeRegister("pe", 0x00);
  EXPECT_EQ(bung->state("pending"), 0U) << "其他值复位";

  spec.options["variant"] = std::string("yuxing");
  const std::unique_ptr<hw::CartridgeDevice> yuxing = catalog.createBus(spec, environment);
  yuxing->reset(true);
  yuxing->writeRegister("scrambled", 0xFF);
  yuxing->writeRegister("scrambled", 0xC0);
  yuxing->writeRegister("scrambled", 0xC0);
  EXPECT_EQ(yuxing->state("pending"), 1U) << "$FF 之后两个 $Cx 拼成一个字节（异或 $41 后是一帧的开头）";
  EXPECT_THROW(yuxing->writeRegister("mars", 0), std::out_of_range);
}

TEST(HardwareCatalog, ReportsTheTraitsOfEachType) {
  const StandardHardwareCatalog catalog;
  EXPECT_TRUE(catalog.traits(hw::DeviceRole::Port, "keyboard-xt").keyboard);
  EXPECT_TRUE(catalog.traits(hw::DeviceRole::Port, "mouse-ps2").mouse);
  EXPECT_FALSE(catalog.traits(hw::DeviceRole::Port, "mouse-ps2").keyboard);
  EXPECT_TRUE(catalog.traits(hw::DeviceRole::Port, "mouse-yuxing").mouse);  EXPECT_TRUE(catalog.traits(hw::DeviceRole::Port, "printer-status-line").printer);
  EXPECT_TRUE(catalog.traits(hw::DeviceRole::Bus, "printer-parallel").printer);
  EXPECT_TRUE(catalog.traits(hw::DeviceRole::Bus, "keyboard-bung").keyboard);
  EXPECT_TRUE(catalog.traits(hw::DeviceRole::Bus, "mouse-bung").mouse);
  const hw::DeviceTraits fdc = catalog.traits(hw::DeviceRole::Bus, "fdc-upd765");
  EXPECT_FALSE(fdc.keyboard || fdc.mouse || fdc.printer);
  const hw::DeviceTraits unknown = catalog.traits(hw::DeviceRole::Bus, "nothing");
  EXPECT_FALSE(unknown.keyboard || unknown.mouse || unknown.printer) << "不认识的类型没有任何特性";
}

TEST(HardwareCatalog, OnlyKeyboardsMayHaveAKeymap) {
  const StandardHardwareCatalog catalog;
  hw::HardwareDevice mouse = deviceSpec("mouse", "mouse-ps2");
  mouse.keymap["KeyA"] = "KeyB";
  EXPECT_NE(catalog.check(hw::DeviceRole::Port, mouse).find("不能写键位表"), std::string::npos);
  hw::HardwareDevice speech = busSpec("speech", "speech-lpc", {hw::RegisterRoute{0x4600, 0xFFFF, "status", "data"}});
  speech.keymap["KeyA"] = "KeyB";
  EXPECT_NE(catalog.check(hw::DeviceRole::Bus, speech).find("不能写键位表"), std::string::npos);
}

TEST(HardwareCatalog, TheStatusLinePrinterTakesTheInputPortItIsWiredTo) {
  const StandardHardwareCatalog catalog;
  hw::HardwareDevice printer = deviceSpec("printer", "printer-status-line");
  printer.options["port"] = std::int64_t{1};
  EXPECT_EQ(catalog.check(hw::DeviceRole::Port, printer), "");
  printer.options["port"] = std::int64_t{2};
  EXPECT_EQ(catalog.check(hw::DeviceRole::Port, printer), "");
  printer.options["port"] = std::int64_t{3};
  EXPECT_NE(catalog.check(hw::DeviceRole::Port, printer), "") << "只有 $4016、$4017 两个输入口";
}

/** 接着打印机的并口：状态线是在线、不忙。 */
class ConnectedPort final : public hw::ParallelPort {
 public:
  void writeData(std::uint8_t /*value*/) override {}
  void setStrobeN(bool /*high*/) override {}
  void setSelectPrinterN(bool /*high*/) override {}
  void setLineFeedN(bool /*high*/) override {}
  void setReset(bool /*high*/) override {}
  [[nodiscard]] bool ack() const override { return true; }
  [[nodiscard]] bool paperOut() const override { return false; }
  [[nodiscard]] bool select() const override { return true; }
  [[nodiscard]] bool error() const override { return false; }
  [[nodiscard]] bool busyN() const override { return true; }
  void reset() override {}
};

TEST(HardwareCatalog, TheStatusLinePrinterOccupiesItsPadSocketOnlyWhileAPrinterIsAttached) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  hw::HardwareDevice spec = deviceSpec("printer", "printer-status-line");
  spec.options["port"] = std::int64_t{2};
  const hw::DeviceEnvironment without{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};
  const auto idle = catalog.createPort(spec, without)->padSocket();
  ASSERT_TRUE(idle.has_value());
  EXPECT_FALSE(idle->connected) << "不接打印机时不占用手柄插座";
  ConnectedPort port;
  const hw::DeviceEnvironment with{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, port};
  const auto busy = catalog.createPort(spec, with)->padSocket();
  ASSERT_TRUE(busy.has_value());
  EXPECT_TRUE(busy->connected);
  EXPECT_EQ(busy->pad, 1U) << "port 2 是手柄 2 的插座";
  EXPECT_EQ(busy->occupant, hw::PadOccupant::Printer);
}

TEST(HardwareCatalog, AMouseInThePadSocketIsConnectedFromItsFirstEventUntilItLeaves) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};
  for (const char* type : {"mouse-subor24", "mouse-ps2", "mouse-yuxing"}) {
    const std::unique_ptr<hw::PortDevice> mouse = catalog.createPort(deviceSpec("mouse", type), environment);
    EXPECT_FALSE(mouse->padSocket()->connected) << type << "：界面没有捕获鼠标时不占用插座";
    hw::MouseInput input{};
    input.kind = hw::MouseKind::Move;
    mouse->mouse(input);
    EXPECT_TRUE(mouse->padSocket()->connected) << type;
    EXPECT_EQ(mouse->padSocket()->occupant, hw::PadOccupant::Mouse);
    input.kind = hw::MouseKind::Leave;
    mouse->mouse(input);
    EXPECT_FALSE(mouse->padSocket()->connected) << type << "：放开鼠标后让出插座";
  }
}

TEST(HardwareCatalog, TheYuxingMouseShiftsOutItsPacketOneBitPerRisingEdgeAndDrivesBitZeroInverted) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};
  const std::unique_ptr<hw::PortDevice> mouse = catalog.createPort(deviceSpec("mouse", "mouse-yuxing"), environment);
  hw::MouseInput input{};
  input.kind = hw::MouseKind::Move;
  input.dx = 5;
  input.dy = 2;
  mouse->mouse(input);
  EXPECT_EQ(mouse->read(0x4017).drivenMask, 0) << "默认接在 $4016，$4017 不被驱动";
  /* 每一位：写 0 再写 1 造一个上升沿，再读；读出的位是取反的，第一个上升沿只装包。 */
  const auto readBit = [&] {
    mouse->write(0x4016, 0x00);
    mouse->write(0x4016, 0x01);
    const hw::BusRead bit = mouse->read(0x4016);
    return (bit.drivenMask & bit.value & 0x01) == 0 ? 1 : 0;
  };
  const auto readByte = [&] {
    EXPECT_EQ(readBit(), 0) << "起始位";
    unsigned value = 0;
    for (unsigned bit = 0; bit < 7; ++bit) value = (value << 1) | static_cast<unsigned>(readBit());
    EXPECT_EQ(readBit(), 1) << "停止位";
    return value;
  };
  EXPECT_EQ(readByte(), 0x40U) << "第 1 个字节：固定位 $40，没有按键，位移的高位为 0";
  EXPECT_EQ(readByte(), 2U) << "第 2 个字节：纵向位移的低 6 位";
  EXPECT_EQ(readByte(), 5U) << "第 3 个字节：横向位移的低 6 位";
}

TEST(HardwareCatalog, TheBungKeyboardReportsAKeyOnTheNextFrameAsAnIrqEvent) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};
  const std::unique_ptr<hw::CartridgeDevice> keyboard = catalog.createBus(deviceSpec("keyboard", "keyboard-bung"), environment);
  std::vector<std::string> events;
  keyboard->setEventListener([&](std::string_view event) { events.emplace_back(event); });
  keyboard->reset(true);
  EXPECT_TRUE(keyboard->setKey("KeyA", true));
  EXPECT_FALSE(keyboard->setKey("NoSuchKey", true));
  EXPECT_TRUE(events.empty()) << "按键在下一帧才报告";
  scheduler.advance(static_cast<hw::MasterTime>(FLOPPY_CLOCK_HZ / FRAMES_PER_SECOND));
  EXPECT_EQ(events, (std::vector<std::string>{"irq"}));
  keyboard->readRegister("status", false);
  EXPECT_EQ(keyboard->state("requesting"), 1U) << "peek 不清中断请求";
  keyboard->readRegister("status", true);
  EXPECT_EQ(events, (std::vector<std::string>{"irq", "irqRelease"}));
}

TEST(HardwareCatalog, TheBungMouseHandsOverItsMotionAsAThreeByteReport) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};
  const std::unique_ptr<hw::CartridgeDevice> mouse = catalog.createBus(deviceSpec("mouse", "mouse-bung"), environment);
  mouse->reset(true);
  hw::MouseInput input{};
  input.kind = hw::MouseKind::Move;
  input.dx = 3;
  input.dy = -2;
  input.buttons = 1;
  EXPECT_TRUE(mouse->mouse(input));
  EXPECT_EQ(mouse->readRegister("report0", true), 0xC0) << "没有取走之前是空报告";
  mouse->writeRegister("take", 0);
  EXPECT_EQ(mouse->readRegister("report0", true), 0xEC) << "左键与纵向位移的高两位";
  EXPECT_EQ(mouse->readRegister("report1", true), 0x83);
  EXPECT_EQ(mouse->readRegister("report2", true), 0xBE);
}

TEST(HardwareCatalog, TheDiskIiControllerDrivesTheHostsFloppyA) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  Floppy floppy;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, &floppy.bay, noPrinter};
  const std::unique_ptr<hw::CartridgeDevice> disk = catalog.createBus(deviceSpec("disk", "disk2"), environment);
  disk->reset(true);
  EXPECT_EQ(disk->state("inserted"), 0U);
  EXPECT_EQ(disk->state("motor"), 0U);
  disk->writeRegister("r9", 0);
  EXPECT_EQ(disk->state("motor"), 1U) << "r9 是马达开";
  EXPECT_EQ(disk->readRegister("r12", false), 0) << "peek 不碰控制器";
  EXPECT_THROW(disk->readRegister("r16", true), std::out_of_range);
}

TEST(HardwareCatalog, TheDiskIiControllerNeedsTheFloppyOfTheHost) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  const hw::DeviceEnvironment noFloppy{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};
  EXPECT_THROW(static_cast<void>(catalog.createBus(deviceSpec("disk", "disk2"), noFloppy)), ember::shared::CoreError);
}

TEST(HardwareCatalog, CheckRejectsUnknownOptionsAndBadFloppyRegisterNames) {
  const StandardHardwareCatalog catalog;

  hw::HardwareDevice fdc = busSpec("fdc", "fdc-upd765", {hw::RegisterRoute{0x4304, 0xFFFF, "r4", "r5"}});
  EXPECT_EQ(catalog.check(hw::DeviceRole::Bus, fdc), "");
  fdc.options["speed"] = std::int64_t{1};
  EXPECT_NE(catalog.check(hw::DeviceRole::Bus, fdc).find("不认识的选项"), std::string::npos);
  fdc.options.clear();
  fdc.routes = {hw::RegisterRoute{0x4304, 0xFFFF, "r8", ""}};
  EXPECT_NE(catalog.check(hw::DeviceRole::Bus, fdc).find("读寄存器只能是 r0、r1"), std::string::npos);
  fdc.routes = {hw::RegisterRoute{0x4304, 0xFFFF, "", "data"}};
  EXPECT_NE(catalog.check(hw::DeviceRole::Bus, fdc).find("写寄存器只能是 r0、r1"), std::string::npos);
}

TEST(HardwareCatalog, CheckRejectsBadSpeechRegisterNamesAndVariants) {
  const StandardHardwareCatalog catalog;
  hw::HardwareDevice speech = busSpec("speech", "speech-lpc", {hw::RegisterRoute{0x4600, 0xFFFF, "status", "data"}});
  EXPECT_EQ(catalog.check(hw::DeviceRole::Bus, speech), "");
  speech.routes = {hw::RegisterRoute{0x4600, 0xFFFF, "status", "yuxing"}};
  EXPECT_NE(catalog.check(hw::DeviceRole::Bus, speech).find("写寄存器只能是"), std::string::npos) << "裕兴式写入的寄存器叫 scrambled";
  speech.routes = {hw::RegisterRoute{0x4600, 0xFFFF, "status", "scrambled"}};
  EXPECT_EQ(catalog.check(hw::DeviceRole::Bus, speech), "");
  speech.options["variant"] = std::int64_t{1};
  EXPECT_NE(catalog.check(hw::DeviceRole::Bus, speech).find("必须是文字"), std::string::npos);
  speech.options.clear();
  speech.routes = {hw::RegisterRoute{0x4600, 0xFFFF, "status", "data"}};
  speech.options["variant"] = std::string("mars");
  EXPECT_NE(catalog.check(hw::DeviceRole::Bus, speech).find("variant"), std::string::npos);
}

TEST(HardwareCatalog, CheckRejectsKeymapTargetsThatAreNotOnTheKeyboard) {
  const StandardHardwareCatalog catalog;
  hw::HardwareDevice keyboard = deviceSpec("keyboard", "keyboard-subor");
  EXPECT_EQ(catalog.check(hw::DeviceRole::Port, keyboard), "");
  keyboard.keymap["KeyZ"] = "NoSuchKey";
  EXPECT_NE(catalog.check(hw::DeviceRole::Port, keyboard).find("不在这个键盘上"), std::string::npos);
}

TEST(HardwareCatalog, TheFloppyControllerReadsAndWritesRegistersByName) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  Floppy floppy;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, &floppy.bay, noPrinter};
  const std::unique_ptr<hw::CartridgeDevice> fdc = catalog.createBus(deviceSpec("fdc", "fdc-upd765"), environment);
  fdc->reset(true);
  EXPECT_EQ(fdc->readRegister("r4", true), 0x80) << "复位后主状态是“就绪、等命令字节”";
  EXPECT_EQ(fdc->readRegister("r4", false), 0x80);
  EXPECT_NO_THROW(fdc->writeRegister("r2", 0x1C));
  EXPECT_THROW(static_cast<void>(fdc->readRegister("r8", true)), std::out_of_range);
  EXPECT_THROW(static_cast<void>(fdc->readRegister("status", true)), std::out_of_range);
  EXPECT_THROW(fdc->writeRegister("data", 0), std::out_of_range);
  EXPECT_THROW(static_cast<void>(fdc->state("nothing")), std::out_of_range);
}

TEST(HardwareCatalog, TheFloppyControllerReportsTheDriveAndNotifiesInterruptsAsEvents) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  Floppy floppy;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, &floppy.bay, noPrinter};
  const std::unique_ptr<hw::CartridgeDevice> fdc = catalog.createBus(deviceSpec("fdc", "fdc-upd765"), environment);
  std::vector<std::string> events;
  fdc->setEventListener([&events](std::string_view name) { events.emplace_back(name); });
  fdc->reset(true);

  EXPECT_EQ(fdc->state("inserted"), 0U);
  floppy.drive->insertImage(std::vector<std::uint8_t>(1440 * 1024), false, "a.img");
  EXPECT_EQ(fdc->state("inserted"), 1U) << "盘片留在驱动器里，随时可以插拔";
  EXPECT_EQ(fdc->state("cylinder"), 0U);

  /* 离开复位后控制器轮询驱动器，约 1000 步之后请求中断。 */
  fdc->writeRegister("r2", 0x1C);
  EXPECT_EQ(fdc->state("motor"), 1U);
  scheduler.advance(1000 * FLOPPY_STEP);
  EXPECT_EQ(fdc->state("irq"), 1U);
  EXPECT_EQ(events, std::vector<std::string>{"irq"});

  fdc->setEventListener({});
  fdc->writeRegister("r2", 0x00);
  fdc->writeRegister("r2", 0x1C);
  scheduler.advance(1000 * FLOPPY_STEP);
  EXPECT_EQ(events.size(), 1U) << "取消通知之后不再回调";
}

TEST(HardwareCatalog, AKeyboardTakesItsKeymapIntoAccount) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};

  hw::HardwareDevice spec = deviceSpec("keyboard", "keyboard-subor");
  spec.keymap["Home"] = "KeyA";
  const std::unique_ptr<hw::PortDevice> keyboard = catalog.createPort(spec, environment);
  EXPECT_TRUE(keyboard->setKey("KeyA", true));
  EXPECT_TRUE(keyboard->setKey("Home", true)) << "键位表把 Home 对应到键盘上的 KeyA";
  EXPECT_FALSE(keyboard->setKey("F24", true)) << "键盘上没有的键位被丢弃";
  EXPECT_EQ(keyboard->read(0x4016).drivenMask, 0) << "键盘只驱动 $4017 的位 1-4";
  EXPECT_EQ(keyboard->read(0x4017).drivenMask, 0x1E);
  EXPECT_THROW(static_cast<void>(keyboard->readRegister("scan", true)), std::out_of_range);
  EXPECT_THROW(keyboard->writeRegister("data", 0), std::out_of_range);
}

TEST(HardwareCatalog, PeekingAKeyboardRegisterDoesNotMoveItsScan) {
  const StandardHardwareCatalog catalog;
  MasterScheduler scheduler;
  const hw::DeviceEnvironment environment{scheduler, FLOPPY_CLOCK_HZ, FRAMES_PER_SECOND, hw::ClockDomain{12}, nullptr, noPrinter};
  const std::unique_ptr<hw::PortDevice> keyboard = catalog.createPort(deviceSpec("keyboard", "keyboard-pyramid"), environment);
  keyboard->reset(true);
  ASSERT_TRUE(keyboard->setKey("ShiftLeft", true)) << "第 0 行列 0";
  const std::uint8_t first = keyboard->readRegister("data", false);
  EXPECT_NE(first, 0);
  EXPECT_EQ(keyboard->readRegister("data", false), first) << "peek 不推进列";
  EXPECT_EQ(keyboard->readRegister("data", true), first);
  EXPECT_EQ(keyboard->readRegister("data", false), 0) << "真正的读推进到列 1";
}

TEST(FcMachineHardware, ADendyDeclarationWithFrameLinesLengthensTheFrame) {
  FcMachine ntsc;
  EXPECT_NEAR(ntsc.framesPerSecond(), 60.0988, 0.001);
  EXPECT_EQ(ntsc.cartridgeCpuClock().ticksPerCycle, 12);

  FcMachine dendy(nullptr, nullptr, nullptr, nullptr, nullptr, hw::Region::Dendy);
  hw::CartridgeHardware hardware;
  hardware.region = hw::Region::Dendy;
  dendy.applyCartridgeHardware(hardware);
  EXPECT_NEAR(dendy.framesPerSecond(), 50.007, 0.01);

  FcMachine longFrame(nullptr, nullptr, nullptr, nullptr, nullptr, hw::Region::Dendy);
  hardware.frameLines = 313;
  longFrame.applyCartridgeHardware(hardware);
  EXPECT_NEAR(longFrame.framesPerSecond(), 49.845, 0.01) << "每帧 313 行";
}

TEST(FcMachineHardware, ADendyMachineRunsAtFiftyHertzWithAFifteenDividedCpu) {
  FcMachine dendy(nullptr, nullptr, nullptr, nullptr, nullptr, hw::Region::Dendy);
  EXPECT_NEAR(dendy.framesPerSecond(), 50.007, 0.01);
  EXPECT_EQ(dendy.cartridgeCpuClock().ticksPerCycle, 15) << "CPU 约 1.7734 MHz";
}

TEST(FcMachineHardware, APalMachineRunsAtFiftyHertzWithASixteenDividedCpu) {
  FcMachine pal(nullptr, nullptr, nullptr, nullptr, nullptr, hw::Region::Pal);
  EXPECT_NEAR(pal.framesPerSecond(), 50.007, 0.01);
  EXPECT_EQ(pal.cartridgeCpuClock().ticksPerCycle, 16) << "任天堂 PAL 红白机的 CPU 约 1.6626 MHz";
}

TEST(FcMachineHardware, ARegionDeclarationNeedsAMachineBuiltForTheSameRegion) {
  hw::CartridgeHardware dendyDeclared;
  dendyDeclared.region = hw::Region::Dendy;
  FcMachine pal(nullptr, nullptr, nullptr, nullptr, nullptr, hw::Region::Pal);
  EXPECT_THROW(pal.applyCartridgeHardware(dendyDeclared), ember::shared::CoreError);
  FcMachine dendy(nullptr, nullptr, nullptr, nullptr, nullptr, hw::Region::Dendy);
  EXPECT_NO_THROW(dendy.applyCartridgeHardware(dendyDeclared));

  hw::CartridgeHardware palDeclared;
  palDeclared.region = hw::Region::Pal;
  FcMachine ntsc;
  EXPECT_THROW(ntsc.applyCartridgeHardware(palDeclared), ember::shared::CoreError);
  EXPECT_NO_THROW(pal.applyCartridgeHardware(palDeclared));
}

TEST(FcMachineHardware, DeclaredDevicesAreFoundById) {
  Floppy floppy;
  FcMachine machine(nullptr, std::make_shared<const StandardHardwareCatalog>(), floppy.drive, nullptr);
  hw::CartridgeHardware hardware;
  hardware.ports.push_back(deviceSpec("keyboard", "keyboard-subor"));
  hardware.bus.push_back(busSpec("fdc", "fdc-upd765", {hw::RegisterRoute{0x4304, 0xFFFF, "r4", ""}}));
  machine.applyCartridgeHardware(hardware);
  EXPECT_NE(machine.cartridgeDevice("keyboard"), nullptr);
  EXPECT_NE(machine.cartridgeDevice("fdc"), nullptr);
  EXPECT_EQ(machine.cartridgeDevice("nothing"), nullptr);
}

TEST(FcMachineHardware, ADeclaredKeyboardBelongsToTheMachine) {
  FcMachine machine(nullptr, std::make_shared<const StandardHardwareCatalog>());
  EXPECT_FALSE(machine.keyboardIsMachineInput());
  hw::CartridgeHardware hardware;
  hardware.ports.push_back(deviceSpec("keyboard", "keyboard-subor"));
  machine.applyCartridgeHardware(hardware);
  EXPECT_TRUE(machine.keyboardIsMachineInput());
  EXPECT_FALSE(machine.hasMouse()) << "键盘不是鼠标";
}

TEST(FcMachineHardware, AFloppyControllerNeedsAMachineWithAFloppy) {
  FcMachine machine(nullptr, std::make_shared<const StandardHardwareCatalog>());
  hw::CartridgeHardware hardware;
  hardware.bus.push_back(busSpec("fdc", "fdc-upd765", {hw::RegisterRoute{0x4304, 0xFFFF, "r4", ""}}));
  try {
    machine.applyCartridgeHardware(hardware);
    FAIL() << "没有软驱的主机不能创建软驱控制器";
  } catch (const ember::shared::CoreError& error) {
    EXPECT_EQ(error.code(), hw::ERROR_FLOPPY_UNAVAILABLE);
  }
}

TEST(FcMachineHardware, ADeviceTypeThatIsNotInTheCatalogIsRejected) {
  FcMachine machine(nullptr, std::make_shared<const StandardHardwareCatalog>());
  hw::CartridgeHardware hardware;
  hardware.bus.push_back(busSpec("radio", "radio", {hw::RegisterRoute{0x4304, 0xFFFF, "r4", ""}}));
  try {
    machine.applyCartridgeHardware(hardware);
    FAIL() << "不在目录里的设备类型应当被拒绝";
  } catch (const ember::shared::CoreError& error) {
    EXPECT_EQ(error.code(), hw::ERROR_DEVICE_UNKNOWN);
  }
}

/** 记录主机交来的复位、按键、鼠标事件，并往声音里加固定电平的设备。 */
class SpyDevice final : public hw::CartridgeDevice {
 public:
  explicit SpyDevice(bool takesMouse) : takesMouse_(takesMouse) {}
  void reset(bool power) override { resets.push_back(power); }
  std::uint8_t readRegister(std::string_view /*name*/, bool /*sideEffects*/) override { return 0; }
  void writeRegister(std::string_view /*name*/, std::uint8_t /*value*/) override {}
  [[nodiscard]] std::uint32_t state(std::string_view /*name*/) const override { return 0; }
  void saveState(hw::StateWriter& /*out*/) const override {}
  void loadState(hw::StateReader& /*in*/) override {}
  void mixAudio(std::vector<float>& samples) override {
    for (float& sample : samples) sample += LEVEL;
  }
  bool setKey(std::string_view code, bool down) override {
    keys.emplace_back(std::string(code), down);
    return true;
  }
  bool mouse(const hw::MouseInput& /*input*/) override {
    ++mice;
    return takesMouse_;
  }
  void releaseAll() override { ++releases; }

  /** 加进每个采样的电平。 */
  static constexpr float LEVEL = 0.25F;
  std::vector<bool> resets;
  std::vector<std::pair<std::string, bool>> keys;
  int mice{0};
  int releases{0};

 private:
  bool takesMouse_;
};

/** 只认得类型 spy 的目录：特性由测试给出，创建的设备都记下来。 */
class SpyCatalog final : public hw::HardwareCatalog {
 public:
  explicit SpyCatalog(hw::DeviceTraits traits) : traits_(traits) {}
  [[nodiscard]] bool knows(hw::DeviceRole role, std::string_view type) const override {
    return role == hw::DeviceRole::Bus && type == "spy";
  }
  [[nodiscard]] hw::DeviceTraits traits(hw::DeviceRole role, std::string_view type) const override {
    return knows(role, type) ? traits_ : hw::DeviceTraits{};
  }
  [[nodiscard]] std::string check(hw::DeviceRole /*role*/, const hw::HardwareDevice& /*spec*/) const override { return {}; }
  [[nodiscard]] std::unique_ptr<hw::PortDevice> createPort(const hw::HardwareDevice& /*spec*/,
                                                           const hw::DeviceEnvironment& /*environment*/) const override {
    throw ember::shared::CoreError(hw::ERROR_DEVICE_UNKNOWN, "没有输入口设备");
  }
  [[nodiscard]] std::unique_ptr<hw::CartridgeDevice> createBus(const hw::HardwareDevice& /*spec*/,
                                                               const hw::DeviceEnvironment& /*environment*/) const override {
    auto device = std::make_unique<SpyDevice>(traits_.mouse);
    created.push_back(device.get());
    return device;
  }

  /** 创建过的设备，按创建顺序。 */
  mutable std::vector<SpyDevice*> created;

 private:
  hw::DeviceTraits traits_;
};

/** 记录收到的页、给出用户所选打印机的输出方。 */
class PageCollector final : public hw::PrinterOutput {
 public:
  void outputPage(hw::PrintedPage page) override { pages.push_back(std::move(page)); }
  [[nodiscard]] hw::PrinterModel model() const override { return hw::PrinterModel::NinePin; }
  [[nodiscard]] hw::PrinterPaper paper() const override { return hw::PrinterPaper::Narrow; }
  std::vector<hw::PrintedPage> pages;
};

/** 声明一个 spy 设备的硬件。 */
hw::CartridgeHardware spyHardware() {
  hw::CartridgeHardware hardware;
  hardware.bus.push_back(busSpec("spy", "spy", {}));
  return hardware;
}

TEST(FcMachineHardware, APrinterIsCreatedOnlyForADeviceThatUsesItAndWhenThereIsAnOutput) {
  PageCollector output;
  FcMachine withOutput(nullptr, std::make_shared<const StandardHardwareCatalog>(), nullptr, nullptr, &output);
  EXPECT_EQ(withOutput.printer(), nullptr) << "没有声明设备时没有打印机";
  hw::CartridgeHardware hardware;
  hardware.bus.push_back(busSpec("printer", "printer-parallel", {hw::RegisterRoute{0x4304, 0xFFFF, "", "data"}}));
  withOutput.applyCartridgeHardware(hardware);
  ASSERT_NE(withOutput.printer(), nullptr);
  EXPECT_FALSE(withOutput.printer()->pageHasContent());

  FcMachine withoutOutput(nullptr, std::make_shared<const StandardHardwareCatalog>());
  withoutOutput.applyCartridgeHardware(hardware);
  EXPECT_EQ(withoutOutput.printer(), nullptr) << "没有输出方时主机不接打印机";

  FcMachine noPrinterDevice(nullptr, std::make_shared<const StandardHardwareCatalog>(), nullptr, nullptr, &output);
  hw::CartridgeHardware keyboardOnly;
  keyboardOnly.ports.push_back(deviceSpec("keyboard", "keyboard-subor"));
  noPrinterDevice.applyCartridgeHardware(keyboardOnly);
  EXPECT_EQ(noPrinterDevice.printer(), nullptr) << "没有用到打印机的设备时不接打印机";
}

TEST(FcMachineHardware, KeysGoOnlyToTheDevicesWhenAKeyboardIsDeclared) {
  auto catalog = std::make_shared<const SpyCatalog>(hw::DeviceTraits{true, false, false});
  FcMachine machine(nullptr, catalog);
  machine.applyCartridgeHardware(spyHardware());
  ASSERT_EQ(catalog->created.size(), 1U);
  EXPECT_TRUE(machine.keyboardIsMachineInput());
  machine.input(hw::KeyInput{"KeyA", true});
  machine.input(hw::KeyInput{"KeyA", false});
  EXPECT_EQ(catalog->created[0]->keys, (std::vector<std::pair<std::string, bool>>{{"KeyA", true}, {"KeyA", false}}));
}

TEST(FcMachineHardware, ADeclaredMouseMakesTheMachineHaveAMouseAndTakesItsEvents) {
  auto catalog = std::make_shared<const SpyCatalog>(hw::DeviceTraits{false, true, false});
  FcMachine machine(nullptr, catalog);
  EXPECT_FALSE(machine.hasMouse());
  machine.applyCartridgeHardware(spyHardware());
  EXPECT_TRUE(machine.hasMouse());
  EXPECT_FALSE(machine.keyboardIsMachineInput()) << "只有鼠标时键盘不属于机器";
  hw::MouseInput input{};
  input.kind = hw::MouseKind::Move;
  input.dx = 1;
  machine.input(input);
  EXPECT_EQ(catalog->created[0]->mice, 1);
}

TEST(FcMachineHardware, BusDevicesAreMixedIntoTheMachinesSound) {
  auto catalog = std::make_shared<const SpyCatalog>(hw::DeviceTraits{});
  FcMachine plain(nullptr, catalog);
  FcMachine withDevice(nullptr, catalog);
  withDevice.applyCartridgeHardware(spyHardware());
  std::vector<float> without;
  std::vector<float> with;
  for (auto [machine, samples] : {std::pair{&plain, &without}, std::pair{&withDevice, &with}}) {
    machine->powerOn();
    machine->runFrame();
    machine->takeAudio(*samples);
  }
  ASSERT_FALSE(with.empty());
  ASSERT_EQ(with.size(), without.size());
  for (std::size_t index = 0; index < with.size(); ++index) {
    EXPECT_NEAR(with[index] - without[index], SpyDevice::LEVEL, 1e-6) << "第 " << index << " 个采样加上了设备的电平";
  }
}

TEST(FcMachineHardware, PowerOnAndResetResetTheDevicesAndReleaseTheirKeys) {
  auto catalog = std::make_shared<const SpyCatalog>(hw::DeviceTraits{true, false, false});
  FcMachine machine(nullptr, catalog);
  machine.applyCartridgeHardware(spyHardware());
  SpyDevice& device = *catalog->created[0];
  machine.powerOn();
  EXPECT_EQ(device.resets, (std::vector<bool>{true}));
  EXPECT_EQ(device.releases, 1);
  machine.softReset();
  EXPECT_EQ(device.resets, (std::vector<bool>{true, false}));
  EXPECT_EQ(device.releases, 2);
}

/**
 * 声明目录里所有真实设备的硬件：输入口上的键盘、鼠标与打印机状态线，
 * 卡带地址范围内的语音、软驱、键盘、鼠标与打印机。
 */
hw::CartridgeHardware allDevicesHardware() {
  hw::CartridgeHardware hardware;
  for (const char* type : {"keyboard-subor", "keyboard-fc", "keyboard-pyramid", "keyboard-xt", "mouse-subor24", "mouse-ps2", "mouse-yuxing", "printer-status-line"}) {
    hardware.ports.push_back(deviceSpec(type, type));
  }
  for (const char* type : {"speech-lpc", "fdc-upd765", "disk2", "printer-parallel", "keyboard-bung", "mouse-bung"}) {
    hardware.bus.push_back(busSpec(type, type, {}));
  }
  return hardware;
}

/** 装好盘片的软驱与带全部设备的主机。 */
struct DeviceRig {
  DeviceRig() : drive(std::make_shared<StandardFloppyDrive>()), machine(nullptr, std::make_shared<const StandardHardwareCatalog>(), drive, nullptr, &output) {
    drive->insertImage(std::vector<std::uint8_t>(143360, 0), false, "disks/a.dsk");
    machine.applyCartridgeHardware(allDevicesHardware());
    machine.powerOn();
  }

  PageCollector output;
  std::shared_ptr<StandardFloppyDrive> drive;
  FcMachine machine;
};

/** 介质还原的替身：把软驱换成指定来源的盘片。 */
class DiskRestorer final : public hw::MediaRestorer {
 public:
  void restoreFloppy(hw::FloppyDrive& drive, const std::string& source) override {
    ++calls;
    if (source.empty()) {
      drive.ejectImage();
    } else {
      drive.insertImage(std::vector<std::uint8_t>(143360, 0), false, source);
    }
  }
  void restoreTape(hw::TapeControl& /*deck*/, const std::string& /*path*/) override {}
  int calls{0};
};

TEST(FcMachineHardware, TheStateOfEveryDeviceComesBackWithASaveAndALoad) {
  DeviceRig rig;
  rig.machine.runFrame();
  rig.machine.input(hw::KeyInput{"KeyA", true});
  hw::MouseInput move{};
  move.kind = hw::MouseKind::Move;
  move.dx = 5;
  move.dy = -3;
  rig.machine.input(move);
  rig.machine.runFrame();
  rig.machine.runFrame();
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  for (int frame = 0; frame < 3; ++frame) rig.machine.runFrame();
  rig.machine.input(hw::KeyInput{"KeyA", false});
  rig.machine.runFrame();
  const std::vector<std::uint8_t> expectedState = rig.machine.saveState();
  ASSERT_NE(expectedState, saved) << "\u53c8\u8fd0\u884c\u4e86\u51e0\u5e27\uff0c\u72b6\u6001\u5e94\u5f53\u53d8\u4e86";

  rig.machine.loadState(saved);
  EXPECT_EQ(rig.machine.saveState(), saved) << "\u8bfb\u6863\u540e\u7acb\u5373\u518d\u5b58\uff0c\u5b57\u8282\u5e94\u5f53\u76f8\u540c";
  for (int frame = 0; frame < 3; ++frame) rig.machine.runFrame();
  rig.machine.input(hw::KeyInput{"KeyA", false});
  rig.machine.runFrame();
  EXPECT_EQ(rig.machine.saveState(), expectedState);
}

TEST(FcMachineHardware, ASaveWithDevicesIsRefusedByAMachineWithADifferentSetOfDevices) {
  DeviceRig rig;
  rig.machine.runFrame();
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  FcMachine plain(nullptr, std::make_shared<const StandardHardwareCatalog>());
  plain.powerOn();
  try {
    plain.loadState(saved);
    FAIL() << "\u8bbe\u5907\u4e0d\u540c\u4e0d\u5e94\u8be5\u8bfb\u5f97\u8fdb\u53bb";
  } catch (const ember::shared::CoreError& error) {
    EXPECT_EQ(error.code(), std::string(hw::ERROR_STATE_CORRUPT));
  }
}

TEST(FcMachineHardware, AFloppyDeviceRestoresTheSavedDiskThroughTheRestorerOrRefusesWithoutOne) {
  DeviceRig rig;
  rig.machine.runFrame();
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  rig.drive->insertImage(std::vector<std::uint8_t>(143360, 0), false, "disks/b.dsk");
  try {
    rig.machine.loadState(saved);
    FAIL() << "\u76d8\u7247\u4e0d\u540c\u4e14\u6ca1\u6709\u4ecb\u8d28\u8fd8\u539f\u65f6\u4e0d\u5e94\u8be5\u8bfb\u5f97\u8fdb\u53bb";
  } catch (const ember::shared::CoreError& error) {
    EXPECT_EQ(error.code(), std::string(hw::ERROR_STATE_CORRUPT));
  }

  DiskRestorer restorer;
  rig.drive->setRestorer(&restorer);
  rig.machine.powerOn();
  rig.drive->insertImage(std::vector<std::uint8_t>(143360, 0), false, "disks/b.dsk");
  rig.machine.loadState(saved);
  EXPECT_EQ(rig.drive->source(), "disks/a.dsk");
  EXPECT_GE(restorer.calls, 1);
  rig.drive->setRestorer(nullptr);
}

}  /* namespace */
