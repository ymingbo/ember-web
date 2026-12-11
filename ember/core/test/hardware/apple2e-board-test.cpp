/*
 * ------------------------------------------------------------------------
 * 名称：apple2e-board-test.cpp
 * 说明：苹果 IIe 主板的测试：辅存与零页的选择（RAMRD、RAMWRT、ALTZP、80STORE 与 PAGE2）、状态位读取、
 *       内部 ROM 与槽 ROM 的切换（INTCXROM、SLOTC3ROM、INTC8ROM 锁存）、语言卡的主存与辅存两份存储、
 *       显示开关（双倍高分辨率、80STORE 时 PAGE2 不切显示页）、增强版读 $C07F、复位，
 *       苹果 IIe 键盘的键码，以及整机按型号选 6502 或 65C02。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：ROM 内容按偏移填充，读到的值就是 ROM 偏移的低字节；引导 PROM 全是 $AA；没有视频，浮空总线读 0。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "bootstrap/machines/apple2e/apple2e-board.hpp"
#include "bootstrap/machines/apple2e/apple2e.hpp"
#include "logic/hardware/disk2/disk2.hpp"
#include "logic/hardware/keyboard-apple2/keyboard-apple2.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/speaker-1bit/speaker-1bit.hpp"

namespace {

using ember::bootstrap::Apple2eBoard;
using ember::bootstrap::Apple2eMachine;
using ember::bootstrap::Apple2eVariant;
using ember::logic::hardware::Apple2KeyboardModel;
using ember::logic::hardware::Disk2;
using ember::logic::hardware::KeyboardApple2;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::Speaker1Bit;
namespace hw = ember::contracts::hardware;
namespace d2 = ember::logic::hardware::disk2;

/** 磁带线：不接任何东西。 */
class FakeTapeLine final : public hw::TapeLine {
 public:
  bool level() override { return false; }
  void drive(bool) override {}
  void setComparator(const hw::TapeComparator&) override {}
  void setEdgeListener(std::function<void(bool, std::uint32_t)>) override {}
};

/** 磁盘认盘函数：测试不认任何镜像。 */
std::optional<d2::Format> chooseNone(std::span<const std::uint8_t> /*image*/) { return std::nullopt; }

/** 并口：什么都不接。 */
class QuietPort final : public hw::ParallelPort {
 public:
  void writeData(std::uint8_t) override {}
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

struct Rig {
  explicit Rig(bool enhanced = false)
      : keyboard(Apple2KeyboardModel::AppleIIe),
        disk(scheduler, 56.0, 14'318'180, chooseNone),
        speaker(14'318'180.0, 44100),
        bootProm(makeProm()),
        board(makeRom(), bootProm, scheduler, keyboard, disk, speaker, tape, port, 14, enhanced) {
    board.reset(true);
  }

  static std::vector<std::uint8_t> makeRom() {
    std::vector<std::uint8_t> rom(Apple2eBoard::ROM_SIZE);
    for (std::size_t index = 0; index < rom.size(); ++index) rom[index] = static_cast<std::uint8_t>(index & 0xFFU);
    return rom;
  }

  static std::array<std::uint8_t, 256> makeProm() {
    std::array<std::uint8_t, 256> prom{};
    prom.fill(0xAA);
    return prom;
  }

  std::uint8_t read(std::uint16_t address) { return board.read(address).value; }
  void write(std::uint16_t address, std::uint8_t value) { board.write(address, value); }
  /** 写一个软开关地址（写 $C00x 才改 MMU 与显示开关）。 */
  void poke(std::uint16_t address) { board.write(address, 0); }

  MasterScheduler scheduler;
  KeyboardApple2 keyboard;
  Disk2 disk;
  Speaker1Bit speaker;
  FakeTapeLine tape;
  QuietPort port;
  std::array<std::uint8_t, 256> bootProm;
  Apple2eBoard board;
};

// ---------------------------------------------------------------- 主存与辅存

TEST(Apple2eBoardMemory, RamReadAndRamWriteSelectMainOrAuxIndependently) {
  Rig rig;
  rig.write(0x1000, 0x11);
  rig.poke(0xC005);  // RAMWRT 开：写辅存
  rig.write(0x1000, 0x22);
  EXPECT_EQ(rig.read(0x1000), 0x11) << "RAMRD 关：读主存";
  EXPECT_EQ(rig.board.auxRam()[0x1000], 0x22);
  rig.poke(0xC003);  // RAMRD 开：读辅存
  EXPECT_EQ(rig.read(0x1000), 0x22);
  rig.poke(0xC004);  // RAMWRT 关：写主存
  rig.write(0x1000, 0x33);
  EXPECT_EQ(rig.board.ram()[0x1000], 0x33);
  EXPECT_EQ(rig.read(0x1000), 0x22) << "读还在辅存";
}

TEST(Apple2eBoardMemory, AltZpSwitchesTheZeroPageAndStackButNotPageTwo) {
  Rig rig;
  rig.write(0x0010, 0x11);
  rig.write(0x0200, 0x55);
  rig.poke(0xC009);  // ALTZP 开
  EXPECT_EQ(rig.board.locateRead(0x0010).kind, Apple2eBoard::Location::Kind::AuxRam);
  EXPECT_EQ(rig.board.locateRead(0x01FF).kind, Apple2eBoard::Location::Kind::AuxRam);
  EXPECT_EQ(rig.board.locateRead(0x0200).kind, Apple2eBoard::Location::Kind::Ram) << "$0200 起不受 ALTZP 影响";
  rig.write(0x0010, 0x22);
  EXPECT_EQ(rig.read(0x0010), 0x22);
  EXPECT_EQ(rig.board.ram()[0x0010], 0x11);
  rig.poke(0xC008);
  EXPECT_EQ(rig.read(0x0010), 0x11);
}

TEST(Apple2eBoardMemory, Store80MakesPage2SelectTheTextPageAndOnlyWithHiresTheHiresPage) {
  Rig rig;
  rig.poke(0xC001);  // 80STORE 开
  rig.board.read(0xC055);  // PAGE2 开
  rig.write(0x0400, 0x44);
  EXPECT_EQ(rig.board.auxRam()[0x0400], 0x44) << "文本页 1 的写走辅存，不看 RAMWRT";
  rig.write(0x2000, 0x66);
  EXPECT_EQ(rig.board.ram()[0x2000], 0x66) << "HIRES 关时 $2000 不受 PAGE2 影响";
  rig.board.read(0xC057);  // HIRES 开
  rig.write(0x2001, 0x77);
  EXPECT_EQ(rig.board.auxRam()[0x2001], 0x77);
  rig.board.read(0xC054);  // PAGE2 关
  EXPECT_EQ(rig.board.locateRead(0x0400).kind, Apple2eBoard::Location::Kind::Ram);
  rig.poke(0xC003);  // RAMRD 开：80STORE 为 1 时文本页仍由 PAGE2 选，不由 RAMRD 选
  EXPECT_EQ(rig.board.locateRead(0x0400).kind, Apple2eBoard::Location::Kind::Ram);
  EXPECT_EQ(rig.board.locateRead(0x0800).kind, Apple2eBoard::Location::Kind::AuxRam) << "文本页以外由 RAMRD 选";
}

// ---------------------------------------------------------------- 状态位

TEST(Apple2eBoardStatus, EachSwitchCanBeReadBackOnBitSeven) {
  Rig rig;
  struct Item {
    std::uint16_t on;
    std::uint16_t status;
  };
  const Item items[] = {{0xC001, 0xC018}, {0xC003, 0xC013}, {0xC005, 0xC014}, {0xC007, 0xC015}, {0xC009, 0xC016}, {0xC00B, 0xC017}, {0xC00D, 0xC01F}, {0xC00F, 0xC01E}};
  for (const Item& item : items) {
    EXPECT_EQ(rig.read(item.status) & 0x80, 0) << std::hex << item.status << " 复位后为 0";
    rig.poke(item.on);
    EXPECT_EQ(rig.read(item.status) & 0x80, 0x80) << std::hex << item.status << " 打开后为 1";
    rig.poke(item.on - 1);
    EXPECT_EQ(rig.read(item.status) & 0x80, 0) << std::hex << item.status << " 关闭后为 0";
  }
  // 显示开关：复位时文本模式，其余关闭。
  EXPECT_EQ(rig.read(0xC01A) & 0x80, 0x80);
  rig.board.read(0xC050);
  rig.board.read(0xC053);
  rig.board.read(0xC055);
  rig.board.read(0xC057);
  EXPECT_EQ(rig.read(0xC01A) & 0x80, 0);
  EXPECT_EQ(rig.read(0xC01B) & 0x80, 0x80);
  EXPECT_EQ(rig.read(0xC01C) & 0x80, 0x80);
  EXPECT_EQ(rig.read(0xC01D) & 0x80, 0x80);
  EXPECT_EQ(rig.read(0xC019) & 0x80, 0x80) << "没接视频时按显示期间算";
}

// ---------------------------------------------------------------- 内部 ROM 与槽 ROM

TEST(Apple2eBoardRom, SlotRomIsReadWhenIntCxRomIsOffAndTheInternalRomWhenItIsOn) {
  Rig rig;
  EXPECT_EQ(rig.read(0xC601), 0xAA) << "槽 6 的引导 PROM";
  EXPECT_EQ(rig.read(0xC401), 0x00) << "空槽读到浮空总线";
  rig.poke(0xC007);  // INTCXROM 开
  EXPECT_EQ(rig.read(0xC601), 0x01) << "内部 ROM（ROM 偏移 $0601）";
  EXPECT_EQ(rig.read(0xC1FF), 0xFF);
  EXPECT_EQ(rig.read(0xC801), 0x01) << "INTCXROM 为 1 时 $C800 起也读内部 ROM";
}

TEST(Apple2eBoardRom, SlotThreeReadsTheInternalRomUntilSlotC3RomIsTurnedOn) {
  Rig rig;
  EXPECT_EQ(rig.read(0xC301), 0x01) << "SLOTC3ROM 为 0：$C300 页是内部 ROM";
  rig.poke(0xC00B);
  EXPECT_EQ(rig.read(0xC301), 0x00) << "SLOTC3ROM 为 1：槽 3 没有卡，读到浮空总线";
}

TEST(Apple2eBoardRom, AccessingSlotThreeSetsIntC8RomAndAccessingCfffClearsIt) {
  Rig rig;
  EXPECT_EQ(rig.read(0xC801), 0x00) << "上电后 $C800 起没有卡用";
  rig.board.peek(0xC300);
  EXPECT_EQ(rig.read(0xC801), 0x00) << "peek 不置位";
  rig.read(0xC300);
  EXPECT_TRUE(rig.board.switches().intC8Rom);
  EXPECT_EQ(rig.read(0xC801), 0x01) << "访问过内部的 $C300 页后 $C800 起也是内部 ROM";
  rig.read(0xCFFF);
  EXPECT_FALSE(rig.board.switches().intC8Rom);
  EXPECT_EQ(rig.read(0xC801), 0x00);
}

TEST(Apple2eBoardRom, SlotThreeAccessDoesNotSetIntC8RomWhenTheSlotRomIsSelected) {
  Rig rig;
  rig.poke(0xC00B);  // SLOTC3ROM 开
  rig.read(0xC300);
  EXPECT_FALSE(rig.board.switches().intC8Rom);
}

// ---------------------------------------------------------------- 语言卡

TEST(Apple2eBoardLanguageCard, AltZpSelectsTheAuxStorageOfTheLanguageCard) {
  Rig rig;
  rig.read(0xC08B);
  rig.read(0xC08B);  // 读 RAM、写允许、bank 1
  rig.write(0xD000, 0x31);
  EXPECT_EQ(rig.board.languageCard()[0], 0x31);
  rig.poke(0xC009);  // ALTZP 开
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, Apple2eBoard::Location::Kind::AuxLanguageCard);
  rig.write(0xD000, 0x32);
  EXPECT_EQ(rig.board.auxLanguageCard()[0], 0x32);
  EXPECT_EQ(rig.board.languageCard()[0], 0x31);
  EXPECT_EQ(rig.read(0xD000), 0x32);
  rig.poke(0xC008);
  EXPECT_EQ(rig.read(0xD000), 0x31);
  EXPECT_EQ(rig.read(0xC011) & 0x80, 0) << "bank 1：$C011 为 0";
  EXPECT_EQ(rig.read(0xC012) & 0x80, 0x80) << "读 RAM：$C012 为 1";
}

// ---------------------------------------------------------------- 显示开关

TEST(Apple2eBoardVideo, DoubleHiresIsTurnedOnByC05EAndOffByC05F) {
  Rig rig;
  EXPECT_FALSE(rig.board.videoMode().doubleHires);
  rig.board.read(0xC05E);
  EXPECT_TRUE(rig.board.videoMode().doubleHires);
  rig.board.read(0xC05F);
  EXPECT_FALSE(rig.board.videoMode().doubleHires);
}

TEST(Apple2eBoardVideo, Page2OnlyChangesTheDisplayedPageWhen80StoreIsOff) {
  Rig rig;
  rig.board.read(0xC055);
  EXPECT_TRUE(rig.board.videoMode().page2);
  rig.poke(0xC001);
  EXPECT_FALSE(rig.board.videoMode().page2) << "80STORE 为 1 时 PAGE2 只选存储";
}

TEST(Apple2eBoardVideo, VideoModeReportsTheAlternateCharsetAnd80Columns) {
  Rig rig;
  rig.poke(0xC00F);
  rig.poke(0xC00D);
  const auto mode = rig.board.videoMode();
  EXPECT_TRUE(mode.altCharset);
  EXPECT_TRUE(mode.column80);
  EXPECT_TRUE(mode.strictDoubleLores);
}

TEST(Apple2eBoardVideo, OnlyTheEnhancedBoardReadsTheDoubleHiresSwitchAtC07F) {
  Rig standard(false);
  Rig enhanced(true);
  standard.board.read(0xC05E);
  enhanced.board.read(0xC05E);
  EXPECT_EQ(standard.read(0xC07F) & 0x80, 0);
  EXPECT_EQ(enhanced.read(0xC07F) & 0x80, 0x80);
  enhanced.board.read(0xC05F);
  EXPECT_EQ(enhanced.read(0xC07F) & 0x80, 0);
}

// ---------------------------------------------------------------- 复位

TEST(Apple2eBoardReset, SoftResetClearsTheSwitchesButKeepsTheMemory) {
  Rig rig;
  rig.poke(0xC009);
  rig.poke(0xC007);
  rig.board.read(0xC057);
  rig.write(0x0010, 0x5A);  // ALTZP 开：写进辅存的零页
  rig.board.reset(false);
  EXPECT_FALSE(rig.board.switches().altZp);
  EXPECT_FALSE(rig.board.switches().intCxRom);
  EXPECT_FALSE(rig.board.switches().hires);
  EXPECT_TRUE(rig.board.switches().text);
  EXPECT_EQ(rig.board.auxRam()[0x0010], 0x5A);
}

// ---------------------------------------------------------------- 键盘

TEST(KeyboardApple2IIe, LettersFollowCapsLockAndShiftAndBackspaceIsDelete) {
  KeyboardApple2 keyboard(Apple2KeyboardModel::AppleIIe);
  keyboard.powerOn();
  EXPECT_EQ(keyboard.asciiFor("KeyA"), 'A') << "大小写锁定上电为开";
  keyboard.setKey("CapsLock", true);
  keyboard.setKey("CapsLock", false);
  EXPECT_EQ(keyboard.asciiFor("KeyA"), 'a');
  keyboard.setKey("ShiftLeft", true);
  EXPECT_EQ(keyboard.asciiFor("KeyA"), 'A');
  keyboard.setKey("ShiftLeft", false);
  EXPECT_EQ(keyboard.asciiFor("Backspace"), 0x7F);
  EXPECT_EQ(keyboard.asciiFor("ArrowLeft"), 0x08);
  EXPECT_EQ(keyboard.asciiFor("ArrowUp"), 0x0B);
  EXPECT_EQ(keyboard.asciiFor("F1"), -1) << "没有中文功能键";
  EXPECT_FALSE(keyboard.setKey("F7", true));
}

namespace {

// 视频一帧的主时钟拍数：每行 65 个周期（最后一个拉长 2 拍）、262 行
constexpr hw::MasterTime FRAME_TICKS = (65 * 14 + 2) * 262;
constexpr hw::MasterTime QUARTER_TICKS = FRAME_TICKS * KeyboardApple2::QUARTER_SECOND_FRAMES;
constexpr hw::MasterTime REPEAT_TICKS = FRAME_TICKS * KeyboardApple2::REPEAT_INTERVAL_FRAMES;

/** 接了调度器、上电后的苹果 IIe 键盘；时钟从 0 起。 */
struct RepeatRig {
  RepeatRig() : keyboard(Apple2KeyboardModel::AppleIIe) {
    keyboard.attachRepeatTimer(scheduler, FRAME_TICKS);
    keyboard.powerOn();
  }
  [[nodiscard]] bool strobe() const { return (keyboard.data() & 0x80U) != 0; }
  MasterScheduler scheduler;
  KeyboardApple2 keyboard;
};

}  // namespace

TEST(KeyboardApple2IIe, AutoRepeatStartsAfterTheThirdQuarterSecondEdgeThenRepeatsEveryFourFrames) {
  RepeatRig rig;
  rig.keyboard.setKey("KeyA", true);
  rig.keyboard.clearStrobe();
  rig.scheduler.advance(3 * QUARTER_TICKS + REPEAT_TICKS - 1);
  EXPECT_FALSE(rig.strobe()) << "起始延迟没过，不重复";
  rig.scheduler.advance(1);
  EXPECT_TRUE(rig.strobe());
  EXPECT_EQ(rig.keyboard.data() & 0x7FU, 'A');
  rig.keyboard.clearStrobe();
  rig.scheduler.advance(REPEAT_TICKS - 1);
  EXPECT_FALSE(rig.strobe());
  rig.scheduler.advance(1);
  EXPECT_TRUE(rig.strobe()) << "之后每 4 帧重新锁存一次";
}

TEST(KeyboardApple2IIe, AutoRepeatDelayDependsOnWhereInTheQuarterSecondPeriodTheKeyWasPressed) {
  RepeatRig rig;
  rig.scheduler.advance(QUARTER_TICKS - 1);
  rig.keyboard.setKey("KeyA", true);
  rig.keyboard.clearStrobe();
  // 周期的最后一拍按下：延迟最短，略多于 2 个周期（约 534 ms）
  rig.scheduler.advance(2 * QUARTER_TICKS + 1 + REPEAT_TICKS - 1);
  EXPECT_FALSE(rig.strobe());
  rig.scheduler.advance(1);
  EXPECT_TRUE(rig.strobe());
  rig.keyboard.setKey("KeyA", false);
  rig.scheduler.advance(QUARTER_TICKS - REPEAT_TICKS);
  rig.keyboard.setKey("KeyB", true);
  rig.keyboard.clearStrobe();
  // 正好在周期的边沿按下：延迟最长，3 个周期（约 801 ms）
  const hw::MasterTime pressed = rig.scheduler.now();
  ASSERT_EQ(pressed % QUARTER_TICKS, 0);
  rig.scheduler.advance(3 * QUARTER_TICKS + REPEAT_TICKS - 1);
  EXPECT_FALSE(rig.strobe());
  rig.scheduler.advance(1);
  EXPECT_TRUE(rig.strobe());
}

TEST(KeyboardApple2IIe, PressingAnotherKeyRestartsTheDelayAndReleasingEverythingStopsTheRepeat) {
  RepeatRig rig;
  rig.keyboard.setKey("KeyA", true);
  rig.scheduler.advance(3 * QUARTER_TICKS + REPEAT_TICKS);
  rig.keyboard.setKey("KeyB", true);
  EXPECT_EQ(rig.keyboard.data() & 0x7FU, 'B') << "按住 A 再按 B，只写出一个 B";
  rig.keyboard.clearStrobe();
  rig.scheduler.advance(3 * QUARTER_TICKS - 1);
  EXPECT_FALSE(rig.strobe()) << "按下别的键后重新等起始延迟";
  rig.scheduler.advance(1);
  EXPECT_TRUE(rig.strobe());
  EXPECT_EQ(rig.keyboard.data() & 0x7FU, 'B');
  rig.keyboard.setKey("KeyB", false);
  rig.keyboard.setKey("KeyA", false);
  rig.keyboard.clearStrobe();
  rig.scheduler.advance(10 * QUARTER_TICKS);
  EXPECT_FALSE(rig.strobe()) << "全部松开后不再重复";
}

TEST(KeyboardApple2IIe, InputEventRepeatsAreIgnoredWhenTheKeyboardRepeatsByItself) {
  RepeatRig rig;
  rig.keyboard.setKey("KeyA", true);
  rig.keyboard.clearStrobe();
  rig.keyboard.setKey("KeyA", true);
  EXPECT_FALSE(rig.strobe());
}

TEST(KeyboardApple2, WithoutTheTimerEveryInputEventLatchesAgain) {
  KeyboardApple2 keyboard(Apple2KeyboardModel::AppleIIe);
  keyboard.powerOn();
  keyboard.setKey("KeyA", true);
  keyboard.clearStrobe();
  keyboard.setKey("KeyA", true);
  EXPECT_NE(keyboard.data() & 0x80U, 0U);
}

// ---------------------------------------------------------------- 整机

TEST(Apple2eMachineVariant, OnlyTheEnhancedMachineRunsThe65C02Instructions) {
  // 复位向量指向 $D000：STZ $10；JMP $D002。6502 把 $64 当成两字节的空操作，不写 $10。
  std::vector<std::uint8_t> rom(Apple2eBoard::ROM_SIZE);
  rom[0x3FFC] = 0x00;
  rom[0x3FFD] = 0xD0;
  const std::uint8_t program[] = {0x64, 0x10, 0x4C, 0x02, 0xD0};
  std::copy(std::begin(program), std::end(program), rom.begin() + 0x1000);
  for (const bool enhanced : {false, true}) {
    Apple2eMachine machine(enhanced ? Apple2eVariant::enhanced() : Apple2eVariant::standard(), rom);
    machine.powerOn();
    machine.board().ram()[0x10] = 0x55;
    machine.run(14 * 100);
    EXPECT_EQ(machine.board().ram()[0x10], enhanced ? 0x00 : 0x55) << (enhanced ? "增强版" : "未增强版");
  }
}

TEST(Apple2eMachineVariant, HasTwoFloppyDrivesAndTheKeyboardBelongsToTheMachine) {
  Apple2eMachine machine(Apple2eVariant::standard(), std::vector<std::uint8_t>(Apple2eBoard::ROM_SIZE));
  EXPECT_EQ(machine.floppyDriveCount(), 2U);
  EXPECT_NE(machine.floppyDrive(0), nullptr);
  EXPECT_NE(machine.floppyDrive(1), nullptr);
  EXPECT_EQ(machine.floppyDrive(2), nullptr);
  EXPECT_TRUE(machine.keyboardIsMachineInput());
}

}  // namespace
