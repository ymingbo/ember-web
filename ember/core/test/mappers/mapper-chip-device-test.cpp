/*
 * ------------------------------------------------------------------------
 * 名称：mapper-chip-device-test.cpp
 * 说明：清单 hardware 声明的设备在卡带里的行为测试：
 *       卡带地址范围内的设备按路由应答读写、没有路由的设备只经脚本访问、
 *       脚本经 ctx.device 读写与取状态、设备事件回调 onDevice、销毁时摘掉事件通知。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：设备用记录读写的假设备代替，设备由假的主机（DevicePads）
 *       持有并按标识交给卡带，与真实主机的做法一致。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "../support/plugin-test-support.hpp"
#include "contracts/hardware/cartridge-device.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/cartridge-host.hpp"
#include "contracts/mappers/mapper-error.hpp"
#include "infra/mappers/mapper-chip.hpp"
#include "shared/errors/core-error.hpp"

namespace {

using nlohmann::json;
using namespace ember::infra::mappers;
namespace hw = ember::contracts::hardware;
namespace mapper_error = ember::contracts::mappers;

constexpr std::uint8_t DEVICE_VALUE = 0x5A;

/** 记录读写的假设备：读任何寄存器得到 DEVICE_VALUE，名字是 bad 的寄存器不存在。 */
class FakeDevice final : public hw::CartridgeDevice {
 public:
  void reset(bool power) override { resets.push_back(power); }
  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    if (name == "bad") throw std::out_of_range("没有这个寄存器");
    reads.emplace_back(std::string(name), sideEffects);
    return DEVICE_VALUE;
  }
  void writeRegister(std::string_view name, std::uint8_t value) override {
    if (name == "bad") throw std::out_of_range("没有这个寄存器");
    writes.emplace_back(std::string(name), value);
  }
  [[nodiscard]] std::uint32_t state(std::string_view name) const override {
    if (name == "ready") return 1;
    throw std::out_of_range("没有这项状态");
  }
  void saveState(hw::StateWriter& /*out*/) const override {}
  void loadState(hw::StateReader& /*in*/) override {}
  void setEventListener(std::function<void(std::string_view)> value) override { listener = std::move(value); }

  std::vector<std::pair<std::string, bool>> reads;
  std::vector<std::pair<std::string, std::uint8_t>> writes;
  std::vector<bool> resets;
  std::function<void(std::string_view)> listener;
};

/** 假的主机：持有标识为 dev 的假设备。 */
class DevicePads final : public hw::CartridgeHost {
 public:
  [[nodiscard]] unsigned padPortCount() const override { return 2; }
  void setButtons(unsigned, std::uint8_t) override {}
  [[nodiscard]] hw::CartridgeDevice* cartridgeDevice(std::string_view id) override { return id == "dev" ? &device : nullptr; }

  FakeDevice device;
};

std::shared_ptr<const LoadedPlugin> makePlugin(const json& manifest, const std::string& script) {
  auto plugin = std::make_shared<LoadedPlugin>();
  plugin->manifest = parseManifest(manifest.dump());
  plugin->script = script;
  return plugin;
}

mapper_error::CartridgeImage makeImage() {
  mapper_error::CartridgeImage image;
  image.prg.assign(16384, 0x11);
  image.chr.assign(8192, 0x22);
  image.description.mapper = 7;
  image.description.prgSize = image.prg.size();
  image.description.chrSize = image.chr.size();
  return image;
}

/** 卡带地址范围内的设备声明：标识 dev，路由由调用方给出，没有路由时设备只经脚本访问。 */
hw::CartridgeHardware busHardware(std::vector<hw::RegisterRoute> routes) {
  hw::HardwareDevice spec;
  spec.id = "dev";
  spec.type = "fake";
  spec.first = 0x4200;
  spec.last = 0x43FF;
  spec.routes = std::move(routes);
  hw::CartridgeHardware hardware;
  hardware.bus.push_back(std::move(spec));
  return hardware;
}

/** 在最小清单上加一个脚本回调的寄存器范围 $5000-$5003。 */
json scriptedManifest() {
  json manifest = json::parse(ember::test::minimalManifest());
  manifest["registers"] = json::parse(R"([{ "bus": "cpu", "range": "$5000-$5003", "read": true, "write": true }])");
  return manifest;
}

/** 卡带加假的主机与记录型 IRQ 引脚。 */
struct Rig {
  Rig(const json& manifest, const std::string& script, const hw::CartridgeHardware& hardware)
      : declared(hardware), chip(std::make_unique<MapperChip>(makePlugin(manifest, script), makeImage(), irq, pads, ScriptLimits{}, nullptr, &declared)) {}

  hw::CartridgeHardware declared;
  ember::test::RecordingIrq irq;
  DevicePads pads;
  std::unique_ptr<MapperChip> chip;
};

TEST(MapperChipDevice, TheRoutesDecideWhichAddressesTheDeviceAnswers) {
  Rig rig(json::parse(ember::test::minimalManifest()), "", busHardware({hw::RegisterRoute{0x4201, 0xFFFF, "a", "b"}, hw::RegisterRoute{0x4300, 0xFFF8, "c", ""}}));
  const hw::BusRead first = rig.chip->cpuSide().read(0x4201);
  EXPECT_EQ(first.value, DEVICE_VALUE);
  EXPECT_EQ(first.drivenMask, 0xFF);
  rig.chip->cpuSide().write(0x4201, 7);
  ASSERT_EQ(rig.pads.device.writes.size(), 1U);
  EXPECT_EQ(rig.pads.device.writes[0], (std::pair<std::string, std::uint8_t>{"b", 7}));

  EXPECT_EQ(rig.chip->cpuSide().read(0x4307).value, DEVICE_VALUE) << "掩码把 $4300-$4307 都对应到同一个寄存器";
  EXPECT_EQ(rig.pads.device.reads.back().first, "c");
  rig.chip->cpuSide().write(0x4300, 1);
  EXPECT_EQ(rig.pads.device.writes.size(), 1U) << "路由没有写寄存器时写入被丢弃";

  const std::size_t reads = rig.pads.device.reads.size();
  EXPECT_EQ(rig.chip->cpuSide().read(0x4202).drivenMask, 0) << "范围内没有路由的地址不驱动数据线";
  EXPECT_EQ(rig.pads.device.reads.size(), reads);
}

TEST(MapperChipDevice, TheDebugReadDoesNotHaveSideEffects) {
  Rig rig(json::parse(ember::test::minimalManifest()), "", busHardware({hw::RegisterRoute{0x4201, 0xFFFF, "a", "b"}}));
  EXPECT_EQ(rig.chip->cpuSide().peek(0x4201).value, DEVICE_VALUE);
  ASSERT_EQ(rig.pads.device.reads.size(), 1U);
  EXPECT_FALSE(rig.pads.device.reads[0].second);
}

TEST(MapperChipDevice, ADeviceWithoutRoutesIsOnlyReachableFromTheScript) {
  const std::string script = R"(export default {
    read(ctx, bus, addr) { return ctx.device('dev').read('x'); },
    write(ctx, bus, addr, value) {
      const device = ctx.device('dev');
      device.write('y', value);
      ctx.log.warn(String(device.peek('z')) + ',' + device.get('ready'));
      device.reset();
    }
  };)";
  Rig rig(scriptedManifest(), script, busHardware({}));
  EXPECT_EQ(rig.chip->cpuSide().read(0x4201).drivenMask, 0) << "没有路由的设备不占卡带地址";
  EXPECT_EQ(rig.chip->cpuSide().read(0x5000).value, DEVICE_VALUE);
  rig.chip->cpuSide().write(0x5000, 9);
  ASSERT_EQ(rig.pads.device.writes.size(), 1U);
  EXPECT_EQ(rig.pads.device.writes[0], (std::pair<std::string, std::uint8_t>{"y", 9}));
  EXPECT_EQ(rig.pads.device.reads.back(), (std::pair<std::string, bool>{"z", false})) << "peek 不带副作用";
  ASSERT_EQ(rig.chip->scriptLog().size(), 1U);
  EXPECT_EQ(rig.chip->scriptLog()[0], std::to_string(DEVICE_VALUE) + ",1");
  EXPECT_EQ(rig.pads.device.resets, (std::vector<bool>{false}));
  EXPECT_FALSE(rig.chip->failure().has_value());
}

TEST(MapperChipDevice, UnknownRegistersStatesAndDevicesAreScriptErrors) {
  for (const std::string body : {"ctx.device('dev').read('bad');", "ctx.device('dev').write('bad', 1);", "ctx.device('dev').get('nothing');", "ctx.device('radio');"}) {
    Rig rig(scriptedManifest(), "export default { read(ctx, bus, addr) { " + body + " return 0; }, write() {} };", busHardware({}));
    static_cast<void>(rig.chip->cpuSide().read(0x5000));
    ASSERT_TRUE(rig.chip->failure().has_value()) << body;
    EXPECT_EQ(rig.chip->failure()->code, mapper_error::ERROR_SCRIPT_ERROR) << body;
  }
}

TEST(MapperChipDevice, ADeviceThatTheHostDoesNotHaveIsAnInvalidPackage) {
  json manifest = json::parse(ember::test::minimalManifest());
  hw::HardwareDevice spec;
  spec.id = "missing";
  spec.type = "fake";
  hw::CartridgeHardware hardware;
  hardware.bus.push_back(spec);
  try {
    Rig rig(manifest, "", hardware);
    FAIL() << "主机上没有这个设备时应当抛出异常";
  } catch (const ember::shared::CoreError& error) {
    EXPECT_EQ(error.code(), mapper_error::ERROR_INVALID_PACKAGE);
    EXPECT_NE(std::string(error.what()).find("missing"), std::string::npos) << error.what();
  }
}

TEST(MapperChipDevice, DeviceEventsCallOnDeviceAndTheScriptCanRaiseTheIrq) {
  Rig rig(json::parse(ember::test::minimalManifest()), "export default { onDevice(ctx, id, event) { ctx.log.warn(id + ':' + event); ctx.irq.assert(); } };", busHardware({}));
  ASSERT_TRUE(rig.pads.device.listener);
  rig.pads.device.listener("irq");
  ASSERT_EQ(rig.chip->scriptLog().size(), 1U);
  EXPECT_EQ(rig.chip->scriptLog()[0], "dev:irq");
  EXPECT_TRUE(rig.irq.active());
  EXPECT_FALSE(rig.chip->failure().has_value());
}

TEST(MapperChipDevice, AScriptWithoutOnDeviceDoesNotListenToTheDevice) {
  Rig plain(json::parse(ember::test::minimalManifest()), "", busHardware({}));
  EXPECT_FALSE(plain.pads.device.listener);
  Rig withScript(json::parse(ember::test::minimalManifest()), "export default { onTimer() {} };", busHardware({}));
  EXPECT_FALSE(withScript.pads.device.listener);
}

TEST(MapperChipDevice, ADestroyedCartridgeRemovesItsEventListener) {
  Rig rig(json::parse(ember::test::minimalManifest()), "export default { onDevice() {} };", busHardware({}));
  EXPECT_TRUE(rig.pads.device.listener);
  rig.chip.reset();
  EXPECT_FALSE(rig.pads.device.listener) << "设备比卡带活得久，卡带销毁后不能再回调它";
}

TEST(MapperChipDevice, AFailingOnDeviceStopsTheScript) {
  Rig rig(json::parse(ember::test::minimalManifest()), "export default { onDevice() { throw new Error('boom'); } };", busHardware({}));
  rig.pads.device.listener("irq");
  ASSERT_TRUE(rig.chip->failure().has_value());
  EXPECT_EQ(rig.chip->failure()->code, mapper_error::ERROR_SCRIPT_ERROR);
  EXPECT_NE(rig.chip->failure()->message.find("onDevice"), std::string::npos);
}

}  /* namespace */
