/*
 * ------------------------------------------------------------------------
 * 名称：apple2-board-test.cpp
 * 说明：苹果 II 主板的测试：语言卡的真机写使能时序（连续两次读奇地址、读偶地址禁止、
 *       写访问只换 bank）、浮空总线（没有设备驱动的读返回视频扫描器正在取的字节）与
 *       槽 1 打印机接口卡的寄存器、状态与驱动程序。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：ROM 内容按偏移填充，读到的值就是 ROM 偏移的低字节；视频用固定的显示来源。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "bootstrap/machines/apple2/apple2-board.hpp"
#include "bootstrap/machines/apple2/apple2.hpp"
#include "bootstrap/machines/common/ram-card.hpp"
#include "logic/hardware/disk2/disk2.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/keyboard-apple2/keyboard-apple2.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/speaker-1bit/speaker-1bit.hpp"

namespace {

using ember::bootstrap::Apple2Board;
using ember::logic::hardware::Apple2VideoMode;
using ember::logic::hardware::Apple2VideoSource;
using ember::logic::hardware::Disk2;
using ember::logic::hardware::KeyboardApple2;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::Speaker1Bit;
namespace hw = ember::contracts::hardware;
namespace d2 = ember::logic::hardware::disk2;

/** 磁带线：只记输出电平。 */
class FakeTapeLine final : public hw::TapeLine {
 public:
  bool level() override { return false; }
  void drive(bool high) override { driven.push_back(high); }
  void setComparator(const hw::TapeComparator&) override {}
  void setEdgeListener(std::function<void(bool, std::uint32_t)>) override {}

  std::vector<bool> driven;
};

/** 磁盘认盘函数：测试不认任何镜像。 */
std::optional<d2::Format> chooseNone(std::span<const std::uint8_t> /*image*/) { return std::nullopt; }

/** 并口：记下收到的数据，状态线由测试设定。 */
class RecordingPort final : public hw::ParallelPort {
 public:
  std::vector<std::uint8_t> data;
  bool ackLevel{false};
  bool busyLevel{true};
  void writeData(std::uint8_t value) override { data.push_back(value); }
  void setStrobeN(bool) override {}
  void setSelectPrinterN(bool) override {}
  void setLineFeedN(bool) override {}
  void setReset(bool) override {}
  bool ack() const override { return ackLevel; }
  bool paperOut() const override { return false; }
  bool select() const override { return true; }
  bool error() const override { return false; }
  bool busyN() const override { return busyLevel; }
  void reset() override {}
};

/** 视频来源：主存字节等于地址低字节，显示开关固定。 */
class FakeVideoSource final : public Apple2VideoSource {
 public:
  Apple2VideoMode videoMode() const override { return mode; }
  std::uint8_t readVideoByte(std::uint16_t address) const override { return static_cast<std::uint8_t>(address & 0xFFU); }

  Apple2VideoMode mode;
};

struct Rig {
  Rig()
      : keyboard(ember::logic::hardware::Apple2KeyboardModel::AppleII),
        disk(scheduler, 56.0, 14'318'180, chooseNone),
        speaker(14'318'180.0, 44100),
        board(makeRom(), bootProm, scheduler, keyboard, disk, speaker, tape, port, 14) {
    board.reset(true);
  }

  static std::vector<std::uint8_t> makeRom() {
    std::vector<std::uint8_t> rom(Apple2Board::ROM_SIZE);
    for (std::size_t index = 0; index < rom.size(); ++index) rom[index] = static_cast<std::uint8_t>(index & 0xFFU);
    return rom;
  }

  std::uint8_t read(std::uint16_t address) { return board.read(address).value; }
  void write(std::uint16_t address, std::uint8_t value) { board.write(address, value); }

  MasterScheduler scheduler;
  KeyboardApple2 keyboard;
  Disk2 disk;
  Speaker1Bit speaker;
  FakeTapeLine tape;
  RecordingPort port;
  std::array<std::uint8_t, 256> bootProm{};
  Apple2Board board;
};

// ---------------------------------------------------------------- 整机的软驱

TEST(Apple2Machine, HasTwoFloppyDrivesAndDriveBIsTheLastArgument) {
  auto driveA = std::make_shared<ember::logic::hardware::StandardFloppyDrive>();
  auto driveB = std::make_shared<ember::logic::hardware::StandardFloppyDrive>();
  ember::bootstrap::Apple2Machine machine(ember::bootstrap::Apple2Variant::plus(), std::vector<std::uint8_t>(Apple2Board::ROM_SIZE), nullptr, nullptr, driveA, nullptr, false, false, driveB);
  EXPECT_EQ(machine.floppyDriveCount(), 2U);
  EXPECT_EQ(machine.floppyDrive(0), driveA.get());
  EXPECT_EQ(machine.floppyDrive(1), driveB.get());
  EXPECT_EQ(machine.floppyDrive(2), nullptr);
}

// ---------------------------------------------------------------- 语言卡

TEST(Apple2BoardLanguageCard, TwoConsecutiveOddReadsEnableRamWrites) {
  Rig rig;
  rig.read(0xC083);  // 读奇地址一次：读 RAM，还没开写允许
  EXPECT_TRUE(rig.board.switches().lcReadRam);
  EXPECT_FALSE(rig.board.switches().lcWriteRam);
  rig.board.write(0xD000, 0x5A);
  EXPECT_EQ(rig.read(0xD000), rig.board.languageCard()[0x1000]) << "写允许没开，写入被忽略";
  rig.read(0xC083);  // 连续第二次读奇地址：打开写允许
  EXPECT_TRUE(rig.board.switches().lcWriteRam);
  rig.board.write(0xD000, 0x5A);
  EXPECT_EQ(rig.read(0xD000), 0x5A);
}

TEST(Apple2BoardLanguageCard, EvenReadDisablesWritesImmediately) {
  Rig rig;
  rig.read(0xC083);
  rig.read(0xC083);
  ASSERT_TRUE(rig.board.switches().lcWriteRam);
  rig.read(0xC080);  // 读偶地址：立即禁止写并清零计数
  EXPECT_FALSE(rig.board.switches().lcWriteRam);
  rig.read(0xC083);  // 只读一次奇地址还不行
  EXPECT_FALSE(rig.board.switches().lcWriteRam);
  rig.read(0xC083);
  EXPECT_TRUE(rig.board.switches().lcWriteRam);
}

TEST(Apple2BoardLanguageCard, WriteAccessOnlyChangesTheBank) {
  Rig rig;
  rig.read(0xC083);
  rig.read(0xC083);
  ASSERT_TRUE(rig.board.switches().lcWriteRam);
  ASSERT_TRUE(rig.board.switches().lcBank2);
  rig.board.write(0xC08B, 0);  // 写访问：bank 1、按位读 RAM，但不改读模式与写允许
  EXPECT_FALSE(rig.board.switches().lcBank2);
  EXPECT_TRUE(rig.board.switches().lcReadRam) << "写访问不改读模式";
  EXPECT_TRUE(rig.board.switches().lcWriteRam) << "写访问不清写允许";
  // bank 1 的 $D000 是语言卡存储偏移 0。
  rig.board.write(0xD000, 0x3C);
  EXPECT_EQ(rig.board.languageCard()[0], 0x3C);
}

TEST(Apple2BoardLanguageCard, OddReadAfterEvenReadNeedsTwoAgain) {
  Rig rig;
  rig.read(0xC081);  // 读 ROM、奇地址计数 1
  rig.read(0xC082);  // 偶地址清零
  rig.read(0xC081);
  EXPECT_FALSE(rig.board.switches().lcWriteRam);
  rig.read(0xC081);
  EXPECT_TRUE(rig.board.switches().lcWriteRam);
}

// ---------------------------------------------------------------- 浮空总线

TEST(Apple2BoardFloatingBus, UndrivenReadsReturnTheVideoScannerByte) {
  Rig rig;
  FakeVideoSource source;
  ember::logic::hardware::VideoApple2 video(rig.scheduler, source, 912, 2);
  video.reset(true);
  rig.board.setVideo(&video);
  // 未接设备的 I/O、空槽与扩展 ROM 区读到的都是扫描器此刻的字节（槽 1 装了打印机卡，空槽取槽 2）。
  for (std::uint16_t address : {std::uint16_t{0xC030}, std::uint16_t{0xC050}, std::uint16_t{0xC070}, std::uint16_t{0xC200}, std::uint16_t{0xC800}}) {
    EXPECT_EQ(rig.read(address), video.floatingBusByte()) << "地址 " << std::hex << address;
  }
  // 时钟推进后扫描器换了地址，读到的字节跟着变。
  rig.scheduler.advance(14 * 30);
  EXPECT_EQ(rig.read(0xC800), video.floatingBusByte());
  // 游戏输入只驱动位 7，低 7 位浮空：按键 0 没按时位 7 为 0。
  const std::uint8_t input = rig.read(0xC061);
  EXPECT_EQ(input, static_cast<std::uint8_t>(video.floatingBusByte() & 0x7FU));
  // 没接视频时浮空总线读 0。
  Rig bare;
  EXPECT_EQ(bare.read(0xC800), 0);
}

TEST(Apple2BoardFloatingBus, PeekHasNoSideEffects) {
  Rig rig;
  const bool before = rig.board.switches().text;
  rig.board.peek(0xC051);  // 图形开关：peek 不翻转
  EXPECT_EQ(rig.board.switches().text, before);
  const std::size_t drivenBefore = rig.tape.driven.size();
  rig.board.peek(0xC020);
  EXPECT_EQ(rig.tape.driven.size(), drivenBefore);
}

// ---------------------------------------------------------------- 打印机接口卡（槽 1）

TEST(Apple2BoardPrinterCard, DataRegisterPassesBytesToThePortAndTextPortMakesABitmapLine) {
  Rig rig;
  rig.write(0xC090, 0x41);
  ASSERT_EQ(rig.port.data.size(), 1U);
  EXPECT_EQ(rig.port.data[0], 0x41);
  rig.port.data.clear();
  // 文本口：字符先排进行里，回车时以 ESC * 位图命令发给并口。
  rig.write(0xC091, 'A');
  EXPECT_TRUE(rig.port.data.empty());
  rig.write(0xC091, 0x0D);
  ASSERT_GE(rig.port.data.size(), 5U);
  EXPECT_EQ(rig.port.data[0], 0x1B);
  EXPECT_EQ(rig.port.data[1], '*');
}

TEST(Apple2BoardPrinterCard, StatusRegistersReadAckAndBusyOnBitSeven) {
  Rig rig;
  rig.port.ackLevel = false;
  EXPECT_EQ(rig.read(0xC1C0), 0x80);
  rig.port.ackLevel = true;
  EXPECT_EQ(rig.read(0xC1C0), 0x00);
  rig.port.busyLevel = true;
  EXPECT_EQ(rig.read(0xC1C4), 0x00);
  rig.port.busyLevel = false;
  EXPECT_EQ(rig.read(0xC1C4), 0x80);
  EXPECT_EQ(rig.read(0xC1C7), 0x00);
}

TEST(Apple2BoardPrinterCard, DriverRomIsAtTheStartOfSlotOne) {
  Rig rig;
  EXPECT_EQ(rig.read(0xC100), 0x48) << "驱动以 PHA 开头";
  EXPECT_EQ(rig.read(0xC119), 0x60) << "驱动以 RTS 结尾";
  EXPECT_EQ(rig.board.locateRead(0xC100).kind, Apple2Board::Location::Kind::PrinterRom);
  EXPECT_EQ(rig.board.locateRead(0xC11A).kind, Apple2Board::Location::Kind::None) << "驱动之外的槽 1 ROM 区没有设备";
  // 状态寄存器的读不产生副作用，peek 也能读到。
  EXPECT_EQ(rig.board.peek(0xC1C4).value, 0x00);
}

TEST(Apple2BoardRamCard128, SlotFourCardGivesItsGlyphsInTheHighSpaceAndTakesWritesWhileWriteIsAllowed) {
  Rig rig;
  ember::bootstrap::RamCard128 card(4);
  card.powerOn();
  rig.board.setRamCard(&card);
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, Apple2Board::Location::Kind::Rom);
  rig.read(0xC0CB);  // 卡：bank 1、驱动窗口、允许写
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, Apple2Board::Location::Kind::RamCard);
  EXPECT_EQ(rig.read(0xD262), card.memory()[0x262]);
  const std::uint8_t before = rig.read(0xD262);
  rig.write(0xD262, static_cast<std::uint8_t>(before ^ 0xFF));
  EXPECT_EQ(rig.read(0xD262), static_cast<std::uint8_t>(before ^ 0xFF)) << "写允许打开时写进卡";
  rig.read(0xC0C8);  // 偶数地址：窗口仍由卡驱动，禁止写
  rig.write(0xD262, before);
  EXPECT_EQ(rig.read(0xD262), static_cast<std::uint8_t>(before ^ 0xFF)) << "写禁止时写不进卡";
  rig.read(0xC0CF);  // 选块 7
  EXPECT_EQ(card.block(), 7U);
  EXPECT_EQ(rig.read(0xD000), card.memory()[7 * ember::bootstrap::RamCard128::BLOCK_SIZE]);
}

}  // namespace