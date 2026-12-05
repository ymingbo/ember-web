/*
 * ------------------------------------------------------------------------
 * 名称：common-adapters-test.cpp
 * 说明：机型共用转接部件的测试：手柄口与 APU 帧计数器的端口转接、DRAM 上电内容、
 *       软驱活动与打印机输出的转接、语音混音、软驱控制器端口转接。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：被转接的设备用记下访问的替身；软驱控制器用真实模块。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "bootstrap/machines/common/dram-power-up.hpp"
#include "bootstrap/machines/common/fdc-port-bridge.hpp"
#include "bootstrap/machines/common/floppy-activity-relay.hpp"
#include "bootstrap/machines/common/pad-apu-port.hpp"
#include "bootstrap/machines/common/printer-output-relay.hpp"
#include "bootstrap/hardware/voice-mixer.hpp"
#include "contracts/hardware/interrupt-sink.hpp"
#include "logic/hardware/fdc-upd765/fdc-upd765.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::FdcPortBridge;
using ember::bootstrap::FloppyActivityRelay;
using ember::bootstrap::PadApuPort;
using ember::bootstrap::PrinterOutputRelay;
using ember::bootstrap::hardware::VoiceMixer;
using ember::logic::hardware::FdcUpd765;
using ember::logic::hardware::MasterScheduler;

/** 记下读写地址与数据的总线设备替身。 */
class RecordingDevice final : public hw::BusDevice {
 public:
  std::vector<std::pair<std::uint16_t, std::uint8_t>> writes;
  std::uint8_t readValue{0x42};
  hw::BusRead read(std::uint16_t) override { return hw::driveBus(readValue); }
  void write(std::uint16_t address, std::uint8_t value) override { writes.emplace_back(address, value); }
};

TEST(PadApuPort, ReadsComeFromThePadAndOnly4017WritesAlsoReachTheApu) {
  RecordingDevice pad;
  RecordingDevice apu;
  PadApuPort port(pad, apu);
  EXPECT_EQ(port.read(0x4016).value, 0x42);
  port.write(0x4016, 0x01);
  ASSERT_EQ(pad.writes.size(), 1U);
  EXPECT_TRUE(apu.writes.empty()) << "$4016 的写不给 APU";
  port.write(0x4017, 0xC0);
  ASSERT_EQ(apu.writes.size(), 1U);
  EXPECT_EQ(apu.writes[0].first, 0x4017);
  EXPECT_EQ(apu.writes[0].second, 0xC0);
  EXPECT_EQ(pad.writes.size(), 2U) << "$4017 的写也给手柄口";
}

TEST(DramPowerUp, FillsDeterministicallyAndChainsStateAcrossBlocks) {
  std::vector<std::uint8_t> first(64, 0);
  std::vector<std::uint8_t> second(64, 0);
  const std::uint32_t state = ember::bootstrap::fillDramPowerUp(first, 0x12345678);
  ember::bootstrap::fillDramPowerUp(second, state);
  /* 同样种子同样内容（可重复），不同块内容不同 */
  std::vector<std::uint8_t> again(64, 0);
  ember::bootstrap::fillDramPowerUp(again, 0x12345678);
  EXPECT_EQ(first, again);
  EXPECT_NE(first, second);
  bool nonZero = false;
  for (std::uint8_t byte : first) nonZero = nonZero || byte != 0;
  EXPECT_TRUE(nonZero) << "上电内容不是全零";
}

/** 记下软驱活动的接收方。 */
class RecordingActivity final : public hw::FloppyActivity {
 public:
  std::vector<std::pair<unsigned, bool>> events;
  void motorChanged(unsigned drive, bool on) override { events.emplace_back(drive, on); }
};

TEST(FloppyActivityRelay, DropsBeforeBindAndForwardsAfter) {
  FloppyActivityRelay relay;
  relay.motorChanged(0, true);  /* 还没绑定：丢弃，不崩 */
  auto target = std::make_shared<RecordingActivity>();
  relay.bind(target);
  relay.motorChanged(1, false);
  ASSERT_EQ(target->events.size(), 1U);
  EXPECT_EQ(target->events[0].first, 1U);
  EXPECT_FALSE(target->events[0].second);
  relay.bind(nullptr);
  relay.motorChanged(0, true);  /* 解绑后丢弃 */
  EXPECT_EQ(target->events.size(), 1U);
}

/** 记下打印页的接收方。 */
class RecordingPrinter final : public hw::PrinterOutput {
 public:
  std::vector<hw::PrintedPage> pages;
  hw::PrinterModel chosen{hw::PrinterModel::TwentyFourPin};
  void outputPage(hw::PrintedPage page) override { pages.push_back(std::move(page)); }
  [[nodiscard]] hw::PrinterModel model() const override { return chosen; }
  [[nodiscard]] hw::PrinterPaper paper() const override { return hw::PrinterPaper::Narrow; }
};

TEST(PrinterOutputRelay, DropsBeforeBindAndForwardsAfter) {
  PrinterOutputRelay relay;
  hw::PrintedPage page;
  page.width = 8;
  page.height = 1;
  page.rows = {0xFF};
  relay.outputPage(page);  /* 还没绑定：丢弃 */
  auto target = std::make_shared<RecordingPrinter>();
  relay.bind(target);
  relay.outputPage(page);
  ASSERT_EQ(target->pages.size(), 1U);
  EXPECT_EQ(target->pages[0].width, 8U);
}

TEST(PrinterOutputRelay, ReportsNoPrinterUntilBoundThenForwardsTheModel) {
  PrinterOutputRelay relay;
  EXPECT_EQ(relay.model(), hw::PrinterModel::None);
  auto target = std::make_shared<RecordingPrinter>();
  target->chosen = hw::PrinterModel::NinePin;
  relay.bind(target);
  EXPECT_EQ(relay.model(), hw::PrinterModel::NinePin);
}

TEST(VoiceMixer, MixesLevelChangesIntoSamplesOverTime) {
  VoiceMixer mixer;
  mixer.note(100, 0.5);
  mixer.note(300, -0.5);
  std::vector<float> samples(4, 0.0F);
  mixer.mixInto(samples, 400);
  /* 4 个采样均匀分布在 (0,400]：时刻 100、200、300、400；100 起 0.5，300 起 -0.5 */
  EXPECT_FLOAT_EQ(samples[0], 0.5F);
  EXPECT_FLOAT_EQ(samples[1], 0.5F);
  EXPECT_FLOAT_EQ(samples[2], -0.5F);
  EXPECT_FLOAT_EQ(samples[3], -0.5F);
  /* 再混一段：电平保持 -0.5 */
  std::vector<float> more(2, 0.0F);
  mixer.mixInto(more, 600);
  EXPECT_FLOAT_EQ(more[0], -0.5F);
  mixer.reset();
  std::vector<float> afterReset(2, 0.2F);
  mixer.mixInto(afterReset, 800);
  EXPECT_FLOAT_EQ(afterReset[0], 0.2F) << "复位后电平归零";
}

TEST(VoiceMixer, ClampsTheMixedSample) {
  VoiceMixer mixer;
  mixer.note(0, 2.0);
  std::vector<float> samples(1, 0.5F);
  mixer.mixInto(samples, 100);
  EXPECT_FLOAT_EQ(samples[0], 1.0F);
}

/** 不产生中断的汇。 */
class NullSink final : public hw::InterruptSink {
 public:
  void raise(std::uint8_t) override {}
};

TEST(FdcPortBridge, MapsPcPortsAndKeepsDebugReadsSideEffectFree) {
  MasterScheduler scheduler;
  NullSink sink;
  FdcUpd765 fdc(scheduler, sink, 0x08, 64, 91);
  fdc.reset(true);
  FdcPortBridge bridge(fdc);
  EXPECT_FALSE(bridge.irqRaised());
  /* 没有定义的端口与调试读的 DMA 数据口、盘片更换位读不到内容 */
  EXPECT_FALSE(bridge.readPcPort(6, true).has_value());
  EXPECT_FALSE(bridge.readPcPort(0, false).has_value());
  EXPECT_FALSE(bridge.readPcPort(1, false).has_value());
  EXPECT_FALSE(bridge.readPcPort(7, false).has_value());
  /* 端口 2 读出数据请求位，端口 3 调试读出中断标志位 */
  EXPECT_EQ(bridge.readPcPort(2, true).value(), 0x00);
  EXPECT_EQ(bridge.readPcPort(3, false).value(), 0x00);
  /* 端口 4 写位 6 是复位脚：拉低复位后主状态就绪 */
  bridge.writePcPort(4, 0x00);
  EXPECT_NE(bridge.readPcPort(4, true).value() & 0x80, 0);
  /* 寄存器号表直接转给控制器 */
  bridge.writeRegister(2, 0x1C);
  EXPECT_EQ(bridge.readRegister(4, true) & 0x80, 0x80);
}

}  /* namespace */