/*
 * ------------------------------------------------------------------------
 * 名称：small-modules-test.cpp
 * 说明：小硬件模块的直接测试：RAM 与镜像 RAM、空设备、卡槽（空槽与插卡带）、名称表显存、
 *       文本转位图打印适配，以及苹果扇区顺序表。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：卡带用只实现契约的替身；并口用记下数据字节的替身。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "contracts/hardware/cartridge.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "logic/hardware/cartridge-slot/standard-cartridge-slot.hpp"
#include "logic/hardware/nametable-ram/nametable-ram.hpp"
#include "logic/hardware/null-device/null-device.hpp"
#include "logic/hardware/printer-text/printer-text.hpp"
#include "logic/hardware/ram/ram-block.hpp"
#include "shared/disk/apple-sector-order.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::logic::hardware::MirroredRam;
using ember::logic::hardware::NametableRam;
using ember::logic::hardware::NullDevice;
using ember::logic::hardware::PrinterText;
using ember::logic::hardware::RamBlock;
using ember::logic::hardware::StandardCartridgeSlot;

/** 只实现契约的卡带替身：两侧各是一块 64K 存储，显存控制线与观察开关可设。 */
class FakeCartridge : public hw::Cartridge {
 public:
  hw::CiramControl control{true, false};
  bool watching{false};
  std::vector<std::uint16_t> videoAddresses;
  int resets{0};

  hw::BusDevice& cpuSide() override { return cpu; }
  hw::BusDevice& ppuSide() override { return ppu; }
  hw::CiramControl ciramControl(std::uint16_t) const override { return control; }
  void reset(bool) override { ++resets; }
  void input(const hw::InputEvent&) override {}
  bool watchesVideoAddress() const override { return watching; }
  void onVideoAddress(std::uint16_t address) override { videoAddresses.push_back(address); }

  struct Side final : public hw::BusDevice {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(0x10000, 0);
    hw::BusRead read(std::uint16_t address) override { return hw::driveBus(bytes[address]); }
    void write(std::uint16_t address, std::uint8_t value) override { bytes[address] = value; }
  };
  Side cpu;
  Side ppu;
};

/** 记下数据字节的并口替身。 */
class RecordingPort final : public hw::ParallelPort {
 public:
  std::vector<std::uint8_t> data;
  void writeData(std::uint8_t value) override { data.push_back(value); }
  void setStrobeN(bool) override {}
  void setSelectPrinterN(bool) override {}
  void setLineFeedN(bool) override {}
  void setReset(bool) override {}
  bool ack() const override { return false; }
  bool paperOut() const override { return false; }
  bool select() const override { return true; }
  bool error() const override { return false; }
  bool busyN() const override { return true; }
  void reset() override {}
};

// ---------------------------------------------------------------- RAM

TEST(RamBlock, ReadsWritesFillsAndRejectsOutOfRange) {
  RamBlock ram(2048);
  EXPECT_EQ(ram.size(), 2048U);
  EXPECT_EQ(ram.read(0), 0);
  EXPECT_TRUE(ram.write(100, 0x5A));
  EXPECT_EQ(ram.read(100), 0x5A);
  ram.fill(0xFF);
  EXPECT_EQ(ram.read(0), 0xFF);
  EXPECT_THROW(static_cast<void>(ram.read(2048)), ember::shared::CoreError);
  EXPECT_THROW(static_cast<void>(ram.write(2048, 0)), ember::shared::CoreError);
  EXPECT_THROW(RamBlock(0), ember::shared::CoreError);
  std::uint8_t out[4]{};
  ram.readBlock(10, out);
  EXPECT_EQ(out[0], 0xFF);
}

TEST(MirroredRam, WrapsAddressesByTheRegionSize) {
  RamBlock ram(2048);
  MirroredRam mirrored(ram);
  mirrored.write(0x0800, 0x3C);  // 2K 镜像：$0800 落在 $0000
  EXPECT_EQ(ram.read(0), 0x3C);
  EXPECT_EQ(mirrored.read(0x1800).value, 0x3C);
  EXPECT_EQ(mirrored.peek(0x0800).value, 0x3C);
}

TEST(NullDevice, ReadsReleaseTheBusAndWritesAreIgnored) {
  NullDevice device;
  EXPECT_EQ(device.read(0x4000).drivenMask, 0);
  device.write(0x4000, 0xFF);
  EXPECT_EQ(device.read(0x4000).drivenMask, 0);
}

// ---------------------------------------------------------------- 卡槽与名称表显存

TEST(StandardCartridgeSlot, EmptySlotReleasesTheBusAndSelectsMainboardCiram) {
  StandardCartridgeSlot slot;
  EXPECT_FALSE(slot.occupied());
  EXPECT_EQ(slot.cpuSide().read(0x8000).drivenMask, 0);
  slot.cpuSide().write(0x8000, 0xFF);  // 丢弃，不崩
  const auto control = slot.ciramControl(0x2000);
  EXPECT_TRUE(control.enable);
  EXPECT_FALSE(control.a10);
}

TEST(StandardCartridgeSlot, InsertedCartridgeServesBothSidesAndEjectRestoresEmpty) {
  StandardCartridgeSlot slot;
  FakeCartridge cartridge;
  cartridge.cpu.bytes[0x8000] = 0xA5;
  slot.insert(cartridge);
  EXPECT_TRUE(slot.occupied());
  EXPECT_EQ(slot.cpuSide().read(0x8000).value, 0xA5);
  slot.cpuSide().write(0x8001, 0x5A);
  EXPECT_EQ(cartridge.cpu.bytes[0x8001], 0x5A);
  slot.reset(true);
  EXPECT_EQ(cartridge.resets, 1);
  slot.eject();
  EXPECT_FALSE(slot.occupied());
  EXPECT_EQ(slot.cpuSide().read(0x8000).drivenMask, 0);
}

TEST(StandardCartridgeSlot, VideoAddressIsForwardedOnlyWhenTheCartridgeWatches) {
  StandardCartridgeSlot slot;
  FakeCartridge cartridge;
  slot.insert(cartridge);
  slot.videoAddress(0x2000);
  EXPECT_TRUE(cartridge.videoAddresses.empty()) << "不观察的卡带不收到通知";
  cartridge.watching = true;
  slot.insert(cartridge);  // 重新插入以更新观察开关
  slot.videoAddress(0x2000);
  ASSERT_EQ(cartridge.videoAddresses.size(), 1U);
  EXPECT_EQ(cartridge.videoAddresses[0], 0x2000);
}

TEST(NametableRam, PagesFollowTheCiramControlLines) {
  // 卡带按地址位 10 给 A10（水平镜像的接法）：$2000 与 $2400 落在不同的 1K 页
  struct AddressA10 final : public FakeCartridge {
    hw::CiramControl ciramControl(std::uint16_t address) const override { return hw::CiramControl{control.enable, (address & 0x400) != 0}; }
  };
  StandardCartridgeSlot slot;
  AddressA10 mapper;
  slot.insert(mapper);
  NametableRam ram(slot);
  ram.write(0x2000, 0x11);
  ram.write(0x2400, 0x22);
  EXPECT_EQ(ram.read(0x2000).value, 0x11);
  EXPECT_EQ(ram.read(0x2400).value, 0x22);
  EXPECT_EQ(ram.read(0x2800).value, 0x11) << "$2800 是 $2000 的镜像";
  // 卡带自带显存（enable=false）时名称表访问转给卡带 PPU 侧
  mapper.control.enable = false;
  mapper.ppu.bytes[0x2000] = 0x77;
  EXPECT_EQ(ram.read(0x2000).value, 0x77);
}

// ---------------------------------------------------------------- 文本打印

TEST(PrinterText, CarriageReturnSendsTheLineAsAnEscBitmap) {
  RecordingPort port;
  PrinterText printer(port);
  printer.write('A');
  printer.write(0x0D);
  // ESC * 1 8 0 后跟 8 列；'A' 的第一列是 0x3E
  ASSERT_GE(port.data.size(), 6U);
  EXPECT_EQ(port.data[0], 0x1B);
  EXPECT_EQ(port.data[1], '*');
  EXPECT_EQ(port.data[2], 1);
  EXPECT_EQ(port.data[3], 8);
  EXPECT_EQ(port.data[4], 0);
  EXPECT_EQ(port.data[5], 0x3E);
  ASSERT_EQ(port.data.size(), 5U + 8U + 1U);
  EXPECT_EQ(port.data.back(), 0x0D) << "位图之后补一个回车，打印头回到左端";
}

TEST(PrinterText, LineFeedAndFormFeedFlushThenSendTheControlByte) {
  RecordingPort port;
  PrinterText printer(port);
  printer.write('B');
  printer.write(0x0A);
  EXPECT_EQ(port.data.back(), 0x0A);
  const std::size_t afterLf = port.data.size();
  printer.write(0x0C);  // 没有已排好的行，只发换页
  EXPECT_EQ(port.data.size(), afterLf + 1);
  EXPECT_EQ(port.data.back(), 0x0C);
}

TEST(PrinterText, OtherControlBytesAreIgnoredAndFullLineWraps) {
  RecordingPort port;
  PrinterText printer(port);
  printer.write(0x07);  // 响铃：忽略
  EXPECT_TRUE(port.data.empty());
  for (int i = 0; i < 80; ++i) printer.write('X');
  EXPECT_TRUE(port.data.empty()) << "满 80 个字符还没发";
  printer.write('Y');  // 第 81 个：先把满行发出再换行
  EXPECT_EQ(port.data[0], 0x1B);
  EXPECT_EQ(port.data[3], 0x80);  // 640 列的低字节
  EXPECT_EQ(port.data[4], 0x02);  // 640 列的高字节
}

// ---------------------------------------------------------------- 扇区顺序表

TEST(AppleSectorOrder, BothTablesArePermutationsOfSixteenSectors) {
  for (const auto* table : {&ember::shared::APPLE_DOS_ORDER, &ember::shared::APPLE_PRODOS_ORDER}) {
    std::vector<bool> seen(16, false);
    for (std::uint8_t sector : *table) {
      ASSERT_LT(sector, 16);
      EXPECT_FALSE(seen[sector]) << "扇区号重复";
      seen[sector] = true;
    }
  }
  EXPECT_EQ(ember::shared::APPLE_DOS_ORDER[1], 13);
  EXPECT_EQ(ember::shared::APPLE_PRODOS_ORDER[1], 2);
}

}  // namespace