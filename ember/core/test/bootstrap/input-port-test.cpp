/*
 * ------------------------------------------------------------------------
 * 名称：input-port-test.cpp
 * 说明：$4016-$4017 输入口的测试：接线表（手柄口接到的位、固定位）、单独信号线按线或合并、
 *       插在手柄插座上的设备接通时占用插座与占用清单、写入交给下层与全部信号源，
 *       以及经典 FC 的磁带与 Family BASIC 键盘两个信号源。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：用假的手柄口设备与真实的磁带机（内存里的磁带来源与录音去向）；
 *       主时钟取 96,000,000 Hz，每个磁带采样 1000 个主时钟周期。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "bootstrap/hardware/input-port.hpp"
#include "bootstrap/hardware/ports/keyboard-lines.hpp"
#include "bootstrap/hardware/ports/tape-port.hpp"
#include "logic/hardware/keyboard-fc/keyboard-fc.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/tape-deck/tape-deck.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::hardware::InputPort;
using ember::bootstrap::hardware::InputPortWiring;
using ember::bootstrap::hardware::KeyboardLines;
using ember::bootstrap::hardware::TapePort;
using ember::logic::hardware::KeyboardFc;

constexpr double MASTER_HZ = 96'000'000.0;
constexpr hw::MasterTime FRAME_TICKS = 1000;

/** 记录写入、读出固定值的手柄口替身。 */
struct FakePad final : hw::BusDevice {
  hw::BusRead read(std::uint16_t /*address*/) override { return hw::BusRead{padValue, 0x1F}; }
  void write(std::uint16_t address, std::uint8_t value) override { writes.emplace_back(address, value); }
  std::uint8_t padValue{0x01};
  std::vector<std::pair<std::uint16_t, std::uint8_t>> writes;
};

/** 驱动固定的位、记下写入的信号源替身。 */
struct FakeSignal final : hw::InputPortDevice {
  FakeSignal(std::uint8_t value, std::uint8_t mask) : read_{value, mask} {}
  void write(std::uint16_t address, std::uint8_t value) override { writes.emplace_back(address, value); }
  hw::BusRead read(std::uint16_t /*address*/) override { return read_; }
  [[nodiscard]] std::optional<hw::PadSocket> padSocket() const override { return socket; }
  hw::BusRead read_;
  std::vector<std::pair<std::uint16_t, std::uint8_t>> writes;
  /** 插在哪个手柄插座上；为空时接在单独的信号线上。 */
  std::optional<hw::PadSocket> socket;
};

class FakeSource final : public hw::TapeSource {
 public:
  explicit FakeSource(std::vector<std::int16_t> right) : right_(std::move(right)) {}
  std::size_t read(std::int16_t* interleaved, std::size_t frames) override {
    std::size_t count = 0;
    while (count < frames && cursor_ < right_.size()) {
      interleaved[count * 2] = 0;
      interleaved[count * 2 + 1] = right_[cursor_++];
      ++count;
    }
    return count;
  }
  void rewind() override { cursor_ = 0; }
  [[nodiscard]] double durationSeconds() const override { return 0; }
  [[nodiscard]] bool stereo() const override { return false; }

 private:
  std::vector<std::int16_t> right_;
  std::size_t cursor_{0};
};

struct RecordingSink final : hw::TapeSink {
  explicit RecordingSink(std::vector<std::int16_t>* target) : samples(target) {}
  void write(const std::int16_t* data, std::size_t count) override { samples->insert(samples->end(), data, data + count); }
  void finish() override {}
  std::vector<std::int16_t>* samples;
};

/** 按经典 FC 的装配组装：标准接线，叠加磁带（有读回使能）与 Family BASIC 键盘（接上时）。 */
struct FcBench {
  FcBench() : deck(scheduler, MASTER_HZ), tape(deck, true), keyboardLines(keyboard), port(pad) {
    port.setLayers({&tape});
  }
  void connectKeyboard() { port.setLayers({&tape, &keyboardLines}); }
  void advanceFrames(std::int64_t frames) { scheduler.advance(frames * FRAME_TICKS); }
  ember::logic::hardware::MasterScheduler scheduler;
  ember::logic::hardware::TapeDeck deck;
  FakePad pad;
  KeyboardFc keyboard;
  TapePort tape;
  KeyboardLines<KeyboardFc> keyboardLines;
  InputPort port;
};

TEST(InputPort, WithoutSignalsThePadAndApuAccessesPassThroughUnchanged) {
  FakePad pad;
  InputPort port(pad);
  const hw::BusRead read = port.read(0x4017);
  EXPECT_EQ(read.value, 0x01);
  EXPECT_EQ(read.drivenMask, 0x1F);
  port.write(0x4017, 0x40);
  ASSERT_EQ(pad.writes.size(), 1U);
  EXPECT_EQ(pad.writes[0], std::make_pair(std::uint16_t{0x4017}, std::uint8_t{0x40}));
}

TEST(InputPort, TheWiringKeepsOnlyThePadBitsItConnectsAndAddsTheFixedBits) {
  FakePad pad;
  pad.padValue = 0x1F;
  const std::array<InputPortWiring, 2> wiring{{{0x01, 0xFE, 0x00}, {0x00, 0xFF, 0xE0}}};
  InputPort port(pad, wiring);
  EXPECT_EQ(port.read(0x4016).value, 0x01) << "$4016 只接手柄口的位 0，其余位固定为 0";
  EXPECT_EQ(port.read(0x4016).drivenMask, 0xFF);
  EXPECT_EQ(port.read(0x4017).value, 0xE0) << "$4017 不接手柄口，位 5-7 固定为 1";
}

TEST(InputPort, SignalsOnSeparateLinesAreOredWithThePad) {
  FakePad pad;
  FakeSignal low(0x00, 0x01);
  FakeSignal high(0x04, 0x04);
  InputPort port(pad);
  port.setLayers({&low, &high});
  const hw::BusRead read = port.read(0x4016);
  EXPECT_EQ(read.value, 0x05) << "驱动 0 的信号源不清掉手柄的位 0";
  EXPECT_EQ(read.drivenMask, 0x1F);
  EXPECT_TRUE(port.occupancies().empty()) << "单独信号线上的设备不占用手柄插座";
}

TEST(InputPort, AConnectedDeviceInThePadSocketOccupiesItAndThePadReadsAsZero) {
  FakePad pad;
  FakeSignal mouse(0x00, 0x01);
  mouse.socket = hw::PadSocket{0, hw::PadOccupant::Mouse, true};
  InputPort port(pad);
  port.setLayers({&mouse});
  EXPECT_EQ(port.read(0x4016).value, 0x00) << "插座被占用时手柄的位读作 0";
  EXPECT_EQ(port.read(0x4017).value, 0x01) << "另一个口的手柄照常工作";
  ASSERT_EQ(port.occupancies().size(), 1U);
  EXPECT_EQ(port.occupancies()[0], (hw::PadOccupancy{0, hw::PadOccupant::Mouse}));
}

TEST(InputPort, ADisconnectedDeviceInThePadSocketIsNotReadAndLeavesThePadAlone) {
  FakePad pad;
  FakeSignal printer(0x04, 0x04);
  printer.socket = hw::PadSocket{0, hw::PadOccupant::Printer, false};
  InputPort port(pad);
  port.setLayers({&printer});
  EXPECT_EQ(port.read(0x4016).value, 0x01) << "没接通时只有手柄的位";
  EXPECT_TRUE(port.occupancies().empty());
  port.write(0x4016, 0x01);
  EXPECT_EQ(printer.writes.size(), 1U) << "写入仍然交给它";
}

TEST(InputPort, WritesReachThePadAndEverySignal) {
  FakePad pad;
  FakeSignal first(0x00, 0x00);
  FakeSignal second(0x00, 0x00);
  second.socket = hw::PadSocket{1, hw::PadOccupant::Mouse, true};
  InputPort port(pad);
  port.setLayers({&first, &second});
  port.write(0x4016, 0x05);
  EXPECT_EQ(pad.writes.size(), 1U);
  EXPECT_EQ(first.writes.size(), 1U);
  EXPECT_EQ(second.writes.size(), 1U);
}

TEST(TapePort, TheTapeSignalAppearsInBitOneOfTheFirstPortOnlyWhenEnabled) {
  FcBench bench;
  bench.deck.load(std::make_unique<FakeSource>(std::vector<std::int16_t>(100, 10000)), "t");
  bench.deck.play();
  bench.advanceFrames(10);
  EXPECT_EQ(bench.port.read(0x4016).value & 0x02, 0) << "没有写过使能位，读回恒为 0";
  bench.port.write(0x4016, 0x04);
  const hw::BusRead read = bench.port.read(0x4016);
  EXPECT_EQ(read.value & 0x03, 0x03) << "手柄的位 0 与磁带的位 1";
  EXPECT_NE(read.drivenMask & 0x02, 0);
  EXPECT_EQ(bench.port.read(0x4017).value & 0x02, 0) << "$4017 没有磁带信号";
  bench.port.write(0x4016, 0x00);
  EXPECT_EQ(bench.port.read(0x4016).value & 0x02, 0) << "使能位清零后读回恒为 0";
}

TEST(TapePort, WithoutAReadEnableTheTapeSignalIsAlwaysReadBack) {
  ember::logic::hardware::MasterScheduler scheduler;
  ember::logic::hardware::TapeDeck deck(scheduler, MASTER_HZ);
  TapePort tape(deck, false);
  deck.load(std::make_unique<FakeSource>(std::vector<std::int16_t>(100, 10000)), "t");
  deck.play();
  scheduler.advance(10 * FRAME_TICKS);
  EXPECT_EQ(tape.read(0x4016).value, 0x02);
}

TEST(TapePort, BitZeroOfTheWriteIsRecordedAsTheTapeSignal) {
  FcBench bench;
  std::vector<std::int16_t> samples;
  bench.deck.record(std::make_unique<RecordingSink>(&samples), "r");
  bench.port.write(0x4016, 0x00);
  bench.advanceFrames(3000);
  bench.port.write(0x4016, 0x05);
  bench.advanceFrames(3000);
  bench.port.write(0x4016, 0x04);
  bench.deck.stop();
  ASSERT_EQ(samples.size(), 2000U);
  EXPECT_EQ(samples[0], 0) << "第一次拉高之前数据线不叠加";
  EXPECT_EQ(samples[1000], ember::logic::hardware::TapeDeck::RECORD_AMPLITUDE);
  EXPECT_EQ(samples[1999], ember::logic::hardware::TapeDeck::RECORD_AMPLITUDE);
}

TEST(KeyboardLines, TheFamilyKeyboardOnlyAnswersOnceConnectedAndSharesTheEnableBitWithTheTape) {
  FcBench bench;
  bench.keyboard.setKey("KeyA", true);
  bench.port.write(0x4016, 0x05);
  bench.port.write(0x4016, 0x04);
  EXPECT_EQ(bench.port.read(0x4017).value & 0x1E, 0) << "没接键盘，不驱动 $4017 的位 1-4";

  bench.connectKeyboard();
  bench.port.write(0x4016, 0x05);
  /*
   * 选列线每由高变低一次，行加 1：走到第 6 行（A S W F2 | 3 E Z X），当前是列 0，A 在 $4017 位 4。
   */
  for (unsigned row = 0; row < 6; ++row) {
    bench.port.write(0x4016, 0x06);
    bench.port.write(0x4016, 0x04);
  }
  EXPECT_EQ(bench.port.read(0x4017).value & 0x1E, 0x0E) << "按下的 A 读 0，其余为 1";
  bench.port.write(0x4016, 0x00);
  EXPECT_EQ(bench.port.read(0x4017).value & 0x1E, 0) << "使能位清零后读出恒为 0";
}

}  /* namespace */
