/*
 * ------------------------------------------------------------------------
 * 名称：bbg-peripherals-test.cpp
 * 说明：步步高鼠标与 $4016-$4017 输入口的测试：鼠标的接通检测、命令与帧格式、位移与按键的编码，
 *       以及按步步高接线组装的输入口把手柄、键盘、鼠标与 APU 写入接在一起
 *       （键盘本身的测试在 keyboard-subor-test.cpp）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-16
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <vector>

#include "bootstrap/hardware/input-port.hpp"
#include "bootstrap/hardware/ports/keyboard-lines.hpp"
#include "bootstrap/machines/bbg/bbg-input-lines.hpp"
#include "bootstrap/machines/common/pad-apu-port.hpp"
#include "logic/hardware/joypad/joypad.hpp"
#include "logic/hardware/keyboard-subor/keyboard-subor.hpp"
#include "logic/hardware/mouse-bbg/mouse-bbg.hpp"
#include "logic/hardware/pad-2a03/pad-2a03.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::BBG_INPUT_WIRING;
using ember::bootstrap::BbgMouseLines;
using ember::bootstrap::PadApuPort;
using ember::bootstrap::hardware::InputPort;
using ember::bootstrap::hardware::KeyboardLines;
using ember::logic::hardware::Joypad;
using ember::logic::hardware::KeyboardSubor;
using ember::logic::hardware::MouseBbg;
using ember::logic::hardware::Pad2a03;

/* ---------------------------------------------------------------- 鼠标 */

/** 按固件的流程让鼠标接通：连续读 $4016 九次。 */
void connect(MouseBbg& mouse) {
  for (unsigned index = 0; index < 9; ++index) mouse.noteStatusRead();
}

/** 发一个命令：先写 $05，再逐位写入（位 2 为 1，位 0 是命令位的反相），共 22 位。 */
void sendCommand(MouseBbg& mouse, std::uint8_t command) {
  mouse.write(0x05);
  for (unsigned bit = 0; bit < 22; ++bit) {
    const bool value = bit < 8 && ((command >> bit) & 1U) != 0;
    mouse.write(static_cast<std::uint8_t>(0x04 | (value ? 0x00 : 0x01)));
  }
}

/** 读一帧：32 位之后再读一次帧间隔；返回帧里的数据字节，起始位或格式不对时返回 -1。 */
int readFrame(MouseBbg& mouse) {
  std::array<std::uint8_t, 32> bits{};
  for (auto& bit : bits) bit = mouse.readLine();
  const std::uint8_t gap = mouse.readLine();
  if (gap != 0) return -1;
  if (bits[0] != 1 || bits[1] != 1 || bits[2] != 0 || bits[3] != 1) return -1;
  int value = 0;
  bool parity = false;
  for (unsigned index = 0; index < 8; ++index) {
    const unsigned base = 4 + index * 3;
    if (bits[base + 1] != 0 || bits[base + 2] != 1) return -1;
    const bool dataBit = bits[base] == 0;
    if (dataBit) value |= 1 << index;
    if (!dataBit) parity = !parity;
  }
  if (bits[28] != (parity ? 1U : 0U)) return -1;
  return value;
}

TEST(MouseBbg, IsNotConnectedUntilNineConsecutiveReadsOf4016) {
  MouseBbg mouse;
  EXPECT_EQ(mouse.readLine(), 0);
  for (unsigned index = 0; index < 8; ++index) mouse.noteStatusRead();
  EXPECT_FALSE(mouse.active());
  mouse.noteStatusRead();
  EXPECT_TRUE(mouse.active());
  EXPECT_EQ(mouse.readLine(), 1) << "接通后空闲时位 0 为 1";
}

TEST(MouseBbg, AReadOf4017OrAWriteBreaksTheConsecutiveReadCount) {
  MouseBbg mouse;
  for (unsigned index = 0; index < 8; ++index) mouse.noteStatusRead();
  static_cast<void>(mouse.readLine());
  mouse.noteStatusRead();
  EXPECT_FALSE(mouse.active());
  for (unsigned index = 0; index < 7; ++index) mouse.noteStatusRead();
  mouse.write(0x00);
  mouse.noteStatusRead();
  EXPECT_FALSE(mouse.active());
}

TEST(MouseBbg, SetRemoteModeAnswersWithAnAcknowledgeAndDisconnects) {
  MouseBbg mouse;
  connect(mouse);
  sendCommand(mouse, 0xF0);
  EXPECT_EQ(readFrame(mouse), 0xFA);
  EXPECT_FALSE(mouse.active()) << "应答发完后回到未接通";
}

TEST(MouseBbg, ReadDataAnswersWithAcknowledgeThenButtonsAndSignedMovement) {
  MouseBbg mouse;
  mouse.move(5, -3, MouseBbg::BUTTON_LEFT);
  connect(mouse);
  sendCommand(mouse, 0xEB);
  EXPECT_EQ(readFrame(mouse), 0xFA);
  EXPECT_EQ(readFrame(mouse), 0x34) << "左键（位 2），横向取反后为负、纵向为负";
  EXPECT_EQ(readFrame(mouse), 0xFD) << "纵向 -3";
  EXPECT_EQ(readFrame(mouse), 0xFB) << "横向取反后 -5";
  EXPECT_FALSE(mouse.active());
}

TEST(MouseBbg, MovementIsAccumulatedUntilReadAndThenCleared) {
  MouseBbg mouse;
  mouse.move(-2, 1, 0);
  mouse.move(-3, 2, MouseBbg::BUTTON_RIGHT);
  connect(mouse);
  sendCommand(mouse, 0xEB);
  static_cast<void>(readFrame(mouse));
  EXPECT_EQ(readFrame(mouse), 0x01) << "右键（位 0），横向取反后为正、纵向为正";
  EXPECT_EQ(readFrame(mouse), 3);
  EXPECT_EQ(readFrame(mouse), 5);
  connect(mouse);
  sendCommand(mouse, 0xEB);
  static_cast<void>(readFrame(mouse));
  EXPECT_EQ(readFrame(mouse), 0x01) << "按键保持";
  EXPECT_EQ(readFrame(mouse), 0);
  EXPECT_EQ(readFrame(mouse), 0);
}

TEST(MouseBbg, MovementOutOfRangeSetsTheOverflowBitAndReadsZero) {
  MouseBbg mouse;
  mouse.move(-300, 400, 0);
  connect(mouse);
  sendCommand(mouse, 0xEB);
  static_cast<void>(readFrame(mouse));
  EXPECT_EQ(readFrame(mouse), 0xC0) << "横向 300 与纵向 400 都溢出";
  EXPECT_EQ(readFrame(mouse), 0);
  EXPECT_EQ(readFrame(mouse), 0);
}

TEST(MouseBbg, ReceivingACommandTogglesTheLineOnEveryRead) {
  MouseBbg mouse;
  connect(mouse);
  mouse.write(0x05);
  EXPECT_EQ(mouse.readLine(), 1);
  EXPECT_EQ(mouse.readLine(), 0);
  EXPECT_EQ(mouse.readLine(), 1);
}

/* ---------------------------------------------------------------- 输入口 */

/** 记下写入的设备，代替 APU。 */
struct RecordingDevice final : hw::BusDevice {
  std::vector<std::pair<std::uint16_t, std::uint8_t>> writes;
  hw::BusRead read(std::uint16_t) override { return hw::releaseBus(); }
  void write(std::uint16_t address, std::uint8_t value) override { writes.emplace_back(address, value); }
};

/** 按步步高主机的装配组装的输入口：手柄口 1 插着手柄，叠加键盘与鼠标。 */
struct Rig {
  Pad2a03 pad;
  Joypad joypad;
  RecordingDevice apu;
  PadApuPort padApu{pad, apu};
  KeyboardSubor keyboard{KeyboardSubor::KeyTable::Bbg};
  MouseBbg mouse;
  KeyboardLines<KeyboardSubor> keyboardLines{keyboard};
  BbgMouseLines mouseLines{mouse};
  InputPort port{padApu, BBG_INPUT_WIRING};
  Rig() {
    pad.port(0).plug(&joypad);
    port.setLayers({&keyboardLines, &mouseLines});
  }
};

TEST(BbgInputWiring, Reads4016AsTheJoypadDataLineOnly) {
  Rig rig;
  rig.joypad.setButtons(0x01);
  rig.port.write(0x4016, 0x01);
  rig.port.write(0x4016, 0x00);
  const hw::BusRead first = rig.port.read(0x4016);
  EXPECT_EQ(first.value, 0x01) << "A 键";
  EXPECT_EQ(first.drivenMask, 0xFF);
  EXPECT_EQ(rig.port.read(0x4016).value, 0x00) << "B 键没按";
}

TEST(BbgInputWiring, Reads4017AsKeyboardAndMouseLinesWithHighBitsSet) {
  Rig rig;
  EXPECT_EQ(rig.port.read(0x4017).value, 0xFE | 0x00) << "没有扫描位置时 4 个键位都是 1，鼠标没接通";
  rig.keyboard.setKey("Digit4", true);
  rig.port.write(0x4016, 0x05);
  rig.port.write(0x4016, 0x04);
  EXPECT_EQ(rig.port.read(0x4017).value, 0xFC) << "位置 1 前半边第 1 个键按下，位 1 为 0";
  rig.port.write(0x4016, 0x06);
  EXPECT_EQ(rig.port.read(0x4017).value, 0xFE) << "后半边没有键按下";
}

TEST(BbgInputWiring, NineReadsOf4016ConnectTheMouseAndTheLineShowsIt) {
  Rig rig;
  for (unsigned index = 0; index < 9; ++index) static_cast<void>(rig.port.read(0x4016));
  EXPECT_EQ(rig.port.read(0x4017).value & 0x01, 0x01);
}

TEST(BbgInputWiring, Writes4016GoToTheJoypadLatchKeyboardAndMouseAndWrites4017GoToTheApu) {
  Rig rig;
  rig.keyboard.setKey("Digit4", true);
  rig.port.write(0x4016, 0x05);
  rig.port.write(0x4016, 0x04);
  EXPECT_EQ(rig.keyboard.read(), 0x1C) << "键盘到了位置 1 的前半边";
  rig.port.write(0x4017, 0x40);
  ASSERT_EQ(rig.apu.writes.size(), 1U);
  EXPECT_EQ(rig.apu.writes[0].first, 0x4017);
  EXPECT_EQ(rig.apu.writes[0].second, 0x40);
}

}  /* namespace */
