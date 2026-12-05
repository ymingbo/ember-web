/*
 * ------------------------------------------------------------------------
 * 名称：cec1-board-test.cpp
 * 说明：中华学习机 CEC-I 主板的测试：存储与 ROM 译码（辅存读开关、$C0B0 选 LOGO/汉字表、
 *       内部 ROM 与槽 ROM、语言卡与辅助零页）、语言卡写允许、$C0B0 寄存器、辅存写丢弃、
 *       汉字字库的选页与位序、打印机接口卡的数据与状态。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：合成 ROM 的四个 16K 块各填一个标记字节，读到的值就是当前响应块的标记。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "bootstrap/machines/cec1/cec1-board.hpp"
#include "bootstrap/machines/common/hanzi-card.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "logic/hardware/disk2/disk2.hpp"
#include "logic/hardware/keyboard-apple2/keyboard-apple2.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/speaker-1bit/speaker-1bit.hpp"
#include "shared/errors/core-error.hpp"

namespace {

using ember::bootstrap::Cec1Board;
using ember::logic::hardware::Disk2;
using ember::logic::hardware::KeyboardApple2;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::Speaker1Bit;
namespace hw = ember::contracts::hardware;
namespace d2 = ember::logic::hardware::disk2;

constexpr std::uint8_t U7_LOW_MARK = 0x07;
constexpr std::uint8_t U7_HIGH_MARK = 0x71;
constexpr std::uint8_t U35_LOW_MARK = 0x35;
constexpr std::uint8_t U35_HIGH_MARK = 0x53;

/** 四个 16K 块各填标记字节的 64K ROM。 */
std::vector<std::uint8_t> markedRom() {
  std::vector<std::uint8_t> rom(Cec1Board::ROM_SIZE);
  for (std::size_t i = 0; i < rom.size(); ++i) {
    rom[i] = i < 0x4000 ? U7_LOW_MARK : i < 0x8000 ? U7_HIGH_MARK : i < 0xC000 ? U35_LOW_MARK : U35_HIGH_MARK;
  }
  return rom;
}

class FakeTapeLine final : public hw::TapeLine {
 public:
  bool level() override { return false; }
  void drive(bool high) override { driven.push_back(high); }
  void setComparator(const hw::TapeComparator&) override {}
  void setEdgeListener(std::function<void(bool, std::uint32_t)>) override {}
  std::vector<bool> driven;
};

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

std::optional<d2::Format> chooseNone(std::span<const std::uint8_t>) { return std::nullopt; }

struct Rig {
  explicit Rig(std::vector<std::uint8_t> rom = markedRom())
      : keyboard(ember::logic::hardware::Apple2KeyboardModel::CecI), disk(scheduler, 56.0, 14'318'180, chooseNone), speaker(14'318'180.0, 44100),
        board(std::move(rom), scheduler, keyboard, disk, speaker, tape, port, 14) {
    board.reset(true);
  }
  std::uint8_t read(std::uint16_t address) { return board.read(address).value; }
  void write(std::uint16_t address, std::uint8_t value) { board.write(address, value); }

  MasterScheduler scheduler;
  KeyboardApple2 keyboard;
  Disk2 disk;
  Speaker1Bit speaker;
  FakeTapeLine tape;
  RecordingPort port;
  Cec1Board board;
};

TEST(Cec1Board, RejectsAWrongRomSize) {
  MasterScheduler scheduler;
  KeyboardApple2 keyboard(ember::logic::hardware::Apple2KeyboardModel::CecI);
  Disk2 disk(scheduler, 56.0, 14'318'180, chooseNone);
  Speaker1Bit speaker(14'318'180.0, 44100);
  FakeTapeLine tape;
  RecordingPort port;
  EXPECT_THROW(Cec1Board(std::vector<std::uint8_t>(1024), scheduler, keyboard, disk, speaker, tape, port, 14), ember::shared::CoreError);
}

TEST(Cec1Board, MainRamAndAuxReadSwitch) {
  Rig rig;
  rig.write(0x0100, 0x5A);
  EXPECT_EQ(rig.read(0x0100), 0x5A);
  // $8000-$BFFF 默认是主存
  rig.write(0x8000, 0x11);
  EXPECT_EQ(rig.read(0x8000), 0x11);
  // 辅存读开关开（$C003）：$8000 读 ROM，$C0B0 位 5=0 选汉字表（U35 低）
  rig.write(0xC003, 0);
  EXPECT_EQ(rig.read(0x8000), U35_LOW_MARK);
  // 位 5=1 选 LOGO（U7 低）
  rig.write(0xC0B0, 0x30);
  EXPECT_EQ(rig.read(0x8000), U7_LOW_MARK);
}

TEST(Cec1Board, InternalRomAndSlotRom) {
  Rig rig;
  // 内部 ROM 关：$C200 读 U35 高（槽 ROM）
  EXPECT_EQ(rig.read(0xC200), U35_HIGH_MARK);
  rig.write(0xC007, 0);  // 内部 ROM 开
  EXPECT_EQ(rig.read(0xC200), U7_HIGH_MARK);
  rig.write(0xC006, 0);  // 关
  EXPECT_EQ(rig.read(0xC200), U35_HIGH_MARK);
}

TEST(Cec1Board, LanguageCardWriteEnableIsTheAddressBitZero) {
  Rig rig;
  // $C083：读 RAM、bank 2、A0=1 允许写
  rig.read(0xC083);
  EXPECT_TRUE(rig.board.switches().lcReadRam);
  EXPECT_TRUE(rig.board.switches().lcWriteRam);
  rig.write(0xD000, 0x5A);
  EXPECT_EQ(rig.board.languageCard()[0x1000], 0x5A);
  EXPECT_EQ(rig.read(0xD000), 0x5A);
  // $C082：A0=0 禁止写、读 ROM
  rig.read(0xC082);
  EXPECT_FALSE(rig.board.switches().lcWriteRam);
  EXPECT_FALSE(rig.board.switches().lcReadRam);
  rig.write(0xD000, 0xFF);
  EXPECT_EQ(rig.board.languageCard()[0x1000], 0x5A) << "禁止写时写入被忽略";
  EXPECT_EQ(rig.read(0xD000), U7_HIGH_MARK);
  // bank 1：$C08B
  rig.read(0xC08B);
  EXPECT_FALSE(rig.board.switches().lcBank2);
  rig.write(0xD000, 0x3C);
  EXPECT_EQ(rig.board.languageCard()[0], 0x3C);
}

TEST(Cec1Board, AltZeroPageSwitchesLanguageCardRamToHanziProgram) {
  Rig rig;
  rig.read(0xC083);  // 读 RAM
  rig.write(0xC009, 0);  // 辅助零页开
  EXPECT_EQ(rig.read(0xD000), U35_HIGH_MARK) << "辅助零页把语言卡 RAM 空间切到汉字程序";
  rig.write(0xC008, 0);  // 关
  EXPECT_EQ(rig.read(0xD000), rig.board.languageCard()[0x1000]);
}

TEST(Cec1Board, AuxRegisterStoresWholeByteAndReadDoesNotDrive) {
  Rig rig;
  EXPECT_EQ(rig.board.switches().aux, 0x10) << "复位值 $10";
  EXPECT_EQ(rig.board.read(0xC0B0).drivenMask, 0) << "读不驱动数据线";
  rig.write(0xC0B0, 0xAB);
  EXPECT_EQ(rig.board.switches().aux, 0xAB);
}

TEST(Cec1Board, AuxWriteSwitchDropsWritesToTheExtensionWindow) {
  Rig rig;
  rig.write(0x4000, 0x11);
  EXPECT_EQ(rig.board.ram()[0x4000], 0x11);
  rig.write(0xC005, 0);  // 辅存写开
  rig.write(0x4000, 0xFF);
  EXPECT_EQ(rig.board.ram()[0x4000], 0x11) << "辅存写开时写进 ROM，丢弃";
  rig.write(0xC004, 0);  // 关
  rig.write(0x4000, 0x22);
  EXPECT_EQ(rig.board.ram()[0x4000], 0x22);
}

TEST(Cec1Board, HanziLibraryPagesAndBitOrder) {
  // 接上字库：U33 填 0x0F、U34 填 0xF0；第 1 页的 U33 起点填 0x33
  std::vector<std::uint8_t> rom = markedRom();
  rom.insert(rom.end(), Cec1Board::LIBRARY_CHIP_SIZE, 0x0F);
  rom.insert(rom.end(), Cec1Board::LIBRARY_CHIP_SIZE, 0xF0);
  rom[Cec1Board::ROM_SIZE + 8192] = 0x33;
  Rig rig(std::move(rom));
  rig.write(0xC003, 0);  // 辅存读开
  rig.write(0xC0B0, 0x00);  // 页 0
  // 偶偏移读 U33、奇偏移读 U34，字节位序相反
  EXPECT_EQ(rig.read(0x4000), 0xF0) << "reverse(0x0F)";
  EXPECT_EQ(rig.read(0x4001), 0x0F) << "reverse(0xF0)";
  rig.write(0xC0B0, 0x01);  // 页 1：芯片地址 8192
  EXPECT_EQ(rig.read(0x4000), 0xCC) << "reverse(0x33)";
}

TEST(Cec1Board, BuiltinHanziFontServesTheAsciiGlyphWhenNoChipsAreAttached) {
  Rig rig;  // 64K ROM 没有接 U33、U34，读内置字库
  rig.write(0xC003, 0);  // 辅存读开
  rig.write(0xC0B0, 0x00);  // 页 0
  // 'A'（字模序号 65）在 $4000 + 65 × 32：第 2 行左半 $08，第 9 行左半 $7F，右半都是 0
  const std::uint16_t glyph = 0x4000 + 65 * 32;
  EXPECT_EQ(rig.read(glyph + 2 * 2), 0x08);
  EXPECT_EQ(rig.read(glyph + 2 * 2 + 1), 0x00);
  EXPECT_EQ(rig.read(glyph + 9 * 2), 0x7F);
  EXPECT_EQ(rig.read(glyph + 9 * 2 + 1), 0x00);
}

TEST(Cec1Board, PrinterCardDataAndStatus) {
  Rig rig;
  rig.write(0xC090, 0x41);
  ASSERT_FALSE(rig.port.data.empty());
  EXPECT_EQ(rig.port.data[0], 0x41);
  // 内部 ROM 关时 $C1C0 读 Ack（反相）、$C1C4 读忙
  rig.port.ackLevel = false;
  EXPECT_EQ(rig.read(0xC1C0), 0x80);
  rig.port.ackLevel = true;
  EXPECT_EQ(rig.read(0xC1C0), 0x00);
  rig.port.busyLevel = true;
  EXPECT_EQ(rig.read(0xC1C4), 0x00);
  rig.port.busyLevel = false;
  EXPECT_EQ(rig.read(0xC1C4), 0x80);
  // 内部 ROM 开时读不到打印机状态
  rig.write(0xC007, 0);
  EXPECT_EQ(rig.read(0xC1C0), U7_HIGH_MARK);
}

TEST(Cec1Board, HanziCardInSlotFourGivesItsGlyphsInTheHighSpaceAndIgnoresWrites) {
  Rig rig;
  ember::bootstrap::HanziCard card(4);
  card.powerOn();
  rig.board.setHanziCard(&card);
  EXPECT_EQ(rig.read(0xD000), U7_HIGH_MARK) << "卡没打开时读主板 ROM";
  rig.read(0xC0CB);  // 卡：bank 1、驱动窗口
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, Cec1Board::Location::Kind::HanziCard);
  EXPECT_EQ(rig.read(0xD260), card.memory()[0x260]);
  EXPECT_NE(rig.read(0xD262), 0) << "槽 19（16 区 20 位）的字模有点";
  const std::uint8_t before = rig.read(0xD262);
  rig.write(0xD262, static_cast<std::uint8_t>(before ^ 0xFF));
  EXPECT_EQ(rig.read(0xD262), before) << "对窗口的写不进卡";
  // 卡驱动窗口优先于主板的语言卡
  rig.read(0xC083);
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, Cec1Board::Location::Kind::HanziCard);
  // 卡的窗口回到主板（偶数地址）后，语言卡重新可见
  rig.write(0xC0CA, 0);
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, Cec1Board::Location::Kind::LanguageCard);
  rig.read(0xC0CD);  // 选块 5
  EXPECT_EQ(card.block(), 5U);
}

TEST(Cec1Board, HanziCardRegistersDoNothingWithoutTheCard) {
  Rig rig;
  rig.read(0xC0CB);
  EXPECT_EQ(rig.read(0xD000), U7_HIGH_MARK);
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, Cec1Board::Location::Kind::Rom);
}

TEST(Cec1Board, ColorIsShownOnlyWhenTheSwitchAndTheAuxRegisterBothAllowIt) {
  Rig rig;
  EXPECT_TRUE(rig.board.videoMode().colorEnabled) << "开关默认在彩色，$C0B0 复位值允许彩色";
  rig.board.setColorSwitch(false);
  EXPECT_FALSE(rig.board.videoMode().colorEnabled) << "开关拨到单色";
  rig.board.setColorSwitch(true);
  rig.write(0xC0B0, 0x00);
  EXPECT_FALSE(rig.board.videoMode().colorEnabled) << "$C0B0 位 4 为 0 也是单色";
  rig.write(0xC0B0, 0x10);
  EXPECT_TRUE(rig.board.videoMode().colorEnabled);
}

TEST(Cec1Board, TheColorSwitchSurvivesAReset) {
  Rig rig;
  rig.board.setColorSwitch(false);
  rig.board.reset(true);
  EXPECT_FALSE(rig.board.videoMode().colorEnabled) << "拨动开关是硬件，复位不改变它";
  rig.board.reset(false);
  EXPECT_FALSE(rig.board.videoMode().colorEnabled);
}

}  // namespace