/*
 * ------------------------------------------------------------------------
 * 名称：cec-board-test.cpp
 * 说明：中华学习机主板的测试：存储与 ROM 译码（辅存读开关、$C0B0 选 LOGO/汉字表、
 *       内部 ROM 与槽 ROM、语言卡与辅助零页）、语言卡写允许、$C0B0 寄存器、辅存写丢弃、
 *       汉字字库的选页与位序、打印机接口卡的数据与状态；CEC-2000 的 256K 辅存与 $C071、
 *       IIe 兼容模式的读写译码、语言卡辅存、80 列与双倍高分辨率开关、IOUDIS，
 *       以及 CEC-E 与 CEC-2000 直接读 ROM 自带的打印机卡驱动。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：合成 ROM 的四个 16K 块各填一个标记字节，读到的值就是当前响应块的标记。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "bootstrap/machines/cec/cec-board.hpp"
#include "bootstrap/machines/cec/cec.hpp"
#include "bootstrap/machines/common/ram-card.hpp"
#include "contracts/hardware/parallel-port.hpp"
#include "logic/hardware/disk2/disk2.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/keyboard-apple2/keyboard-apple2.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/speaker-1bit/speaker-1bit.hpp"
#include "shared/errors/core-error.hpp"

namespace {

using ember::bootstrap::CecBoard;
using ember::bootstrap::CecModel;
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
  std::vector<std::uint8_t> rom(CecBoard::ROM_SIZE);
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
  explicit Rig(std::vector<std::uint8_t> rom = markedRom(), CecModel model = CecModel::CecI)
      : keyboard(ember::logic::hardware::Apple2KeyboardModel::CecI), disk(scheduler, 56.0, 14'318'180, chooseNone), speaker(14'318'180.0, 44100),
        board(std::move(rom), scheduler, keyboard, disk, speaker, tape, port, 14, model) {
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
  CecBoard board;
};

TEST(CecBoard, RejectsAWrongRomSize) {
  MasterScheduler scheduler;
  KeyboardApple2 keyboard(ember::logic::hardware::Apple2KeyboardModel::CecI);
  Disk2 disk(scheduler, 56.0, 14'318'180, chooseNone);
  Speaker1Bit speaker(14'318'180.0, 44100);
  FakeTapeLine tape;
  RecordingPort port;
  EXPECT_THROW(CecBoard(std::vector<std::uint8_t>(1024), scheduler, keyboard, disk, speaker, tape, port, 14), ember::shared::CoreError);
}

TEST(CecMachine, ScansLike262LinesAtAboutSixtyHertzAndOutputsNtsc) {
  ember::bootstrap::CecMachine machine(std::vector<std::uint8_t>(static_cast<std::size_t>(CecBoard::ROM_SIZE)));
  EXPECT_NEAR(machine.framesPerSecond(), 14'318'180.0 / (912.0 * 262.0), 0.001);
  EXPECT_EQ(machine.fixedRegion(), ember::contracts::hardware::Region::Ntsc);
}

TEST(CecMachine, HasTwoFloppyDrivesAndDriveBIsTheLastArgument) {
  auto driveA = std::make_shared<ember::logic::hardware::StandardFloppyDrive>();
  auto driveB = std::make_shared<ember::logic::hardware::StandardFloppyDrive>();
  ember::bootstrap::CecMachine machine(std::vector<std::uint8_t>(CecBoard::ROM_SIZE), nullptr, nullptr, driveA, nullptr, false, false, driveB);
  EXPECT_EQ(machine.floppyDriveCount(), 2U);
  EXPECT_EQ(machine.floppyDrive(0), driveA.get());
  EXPECT_EQ(machine.floppyDrive(1), driveB.get());
  EXPECT_EQ(machine.floppyDrive(2), nullptr);
}

TEST(CecBoard, MainRamAndAuxReadSwitch) {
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

TEST(CecBoard, InternalRomAndSlotRom) {
  Rig rig;
  // 内部 ROM 关：$C200 读 U35 高（槽 ROM）
  EXPECT_EQ(rig.read(0xC200), U35_HIGH_MARK);
  rig.write(0xC007, 0);  // 内部 ROM 开
  EXPECT_EQ(rig.read(0xC200), U7_HIGH_MARK);
  rig.write(0xC006, 0);  // 关
  EXPECT_EQ(rig.read(0xC200), U35_HIGH_MARK);
}

TEST(CecBoard, LanguageCardWriteEnableIsTheAddressBitZero) {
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

TEST(CecBoard, AltZeroPageSwitchesLanguageCardRamToHanziProgram) {
  Rig rig;
  rig.read(0xC083);  // 读 RAM
  rig.write(0xC009, 0);  // 辅助零页开
  EXPECT_EQ(rig.read(0xD000), U35_HIGH_MARK) << "辅助零页把语言卡 RAM 空间切到汉字程序";
  rig.write(0xC008, 0);  // 关
  EXPECT_EQ(rig.read(0xD000), rig.board.languageCard()[0x1000]);
}

TEST(CecBoard, AuxRegisterStoresWholeByteAndReadDoesNotDrive) {
  Rig rig;
  EXPECT_EQ(rig.board.switches().aux, 0x10) << "复位值 $10";
  EXPECT_EQ(rig.board.read(0xC0B0).drivenMask, 0) << "读不驱动数据线";
  rig.write(0xC0B0, 0xAB);
  EXPECT_EQ(rig.board.switches().aux, 0xAB);
}

TEST(CecBoard, AuxWriteSwitchDropsWritesToTheExtensionWindow) {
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

TEST(CecBoard, HanziLibraryPagesAndBitOrder) {
  // 接上字库：U33 填 0x0F、U34 填 0xF0；第 1 页的 U33 起点填 0x33
  std::vector<std::uint8_t> rom = markedRom();
  rom.insert(rom.end(), CecBoard::LIBRARY_CHIP_SIZE, 0x0F);
  rom.insert(rom.end(), CecBoard::LIBRARY_CHIP_SIZE, 0xF0);
  rom[CecBoard::ROM_SIZE + 8192] = 0x33;
  Rig rig(std::move(rom));
  rig.write(0xC003, 0);  // 辅存读开
  rig.write(0xC0B0, 0x00);  // 页 0
  // 偶偏移读 U33、奇偏移读 U34，字节位序相反
  EXPECT_EQ(rig.read(0x4000), 0xF0) << "reverse(0x0F)";
  EXPECT_EQ(rig.read(0x4001), 0x0F) << "reverse(0xF0)";
  rig.write(0xC0B0, 0x01);  // 页 1：芯片地址 8192
  EXPECT_EQ(rig.read(0x4000), 0xCC) << "reverse(0x33)";
}

TEST(CecBoard, BuiltinHanziFontServesTheAsciiGlyphWhenNoChipsAreAttached) {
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

TEST(CecBoard, PrinterCardDataAndStatus) {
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

TEST(CecBoard, RamCard128InSlotFourGivesItsGlyphsInTheHighSpaceAndTakesWritesWhileWriteIsAllowed) {
  Rig rig;
  ember::bootstrap::RamCard128 card(4);
  card.powerOn();
  rig.board.setRamCard(&card);
  EXPECT_EQ(rig.read(0xD000), U7_HIGH_MARK) << "卡没打开时读主板 ROM";
  rig.read(0xC0CB);  // 卡：bank 1、驱动窗口、允许写
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, CecBoard::Location::Kind::RamCard);
  EXPECT_EQ(rig.read(0xD260), card.memory()[0x260]);
  EXPECT_NE(rig.read(0xD262), 0) << "槽 19（16 区 20 位）的字模有点";
  const std::uint8_t before = rig.read(0xD262);
  rig.write(0xD262, static_cast<std::uint8_t>(before ^ 0xFF));
  EXPECT_EQ(rig.read(0xD262), static_cast<std::uint8_t>(before ^ 0xFF)) << "写允许打开时写进卡";
  rig.read(0xC0C8);  // 偶数地址：窗口仍由卡驱动，禁止写
  rig.write(0xD262, before);
  EXPECT_EQ(rig.read(0xD262), static_cast<std::uint8_t>(before ^ 0xFF)) << "写禁止时写不进卡";
  // 卡驱动窗口优先于主板的语言卡
  rig.read(0xC083);
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, CecBoard::Location::Kind::RamCard);
  // 卡的窗口回到主板（偶数地址）后，语言卡重新可见
  rig.write(0xC0CA, 0);
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, CecBoard::Location::Kind::LanguageCard);
  rig.read(0xC0CD);  // 选块 5
  EXPECT_EQ(card.block(), 5U);
}

TEST(CecBoard, RamCard128RegistersDoNothingWithoutTheCard) {
  Rig rig;
  rig.read(0xC0CB);
  EXPECT_EQ(rig.read(0xD000), U7_HIGH_MARK);
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, CecBoard::Location::Kind::Rom);
}

TEST(CecBoard, ColorIsShownOnlyWhenTheSwitchAndTheAuxRegisterBothAllowIt) {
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

TEST(CecBoard, TheColorSwitchSurvivesAReset) {
  Rig rig;
  rig.board.setColorSwitch(false);
  rig.board.reset(true);
  EXPECT_FALSE(rig.board.videoMode().colorEnabled) << "拨动开关是硬件，复位不改变它";
  rig.board.reset(false);
  EXPECT_FALSE(rig.board.videoMode().colorEnabled);
}

TEST(CecBoard, OnlyCec2000HasAuxiliaryRamTheAuxMapRegisterAndEightyColumns) {
  Rig cec1;
  EXPECT_FALSE(cec1.board.hasAuxiliaryRam());
  EXPECT_TRUE(cec1.board.aux().empty());
  cec1.write(0xC071, 0x00);
  EXPECT_EQ(cec1.board.switches().auxMap, 0xFF) << "CEC-I 没有 $C071，写入不起作用";
  EXPECT_FALSE(cec1.board.iieMode());
  cec1.write(0xC00D, 0);
  cec1.write(0xC05E, 0);
  EXPECT_FALSE(cec1.board.videoMode().column80) << "CEC-I 没有 80 列显示";
  EXPECT_FALSE(cec1.board.videoMode().doubleHires);

  Rig cec2000(markedRom(), CecModel::Cec2000);
  EXPECT_TRUE(cec2000.board.hasAuxiliaryRam());
  EXPECT_EQ(cec2000.board.aux().size(), CecBoard::AUX_SIZE);
  EXPECT_EQ(cec2000.board.switches().auxMap, 0xFF) << "复位后是 CEC 模式";
  EXPECT_EQ(cec2000.read(0xC071), 0xFF);
}

TEST(CecBoard, Cec2000KeepsTheCecDecodingWhileBitSevenOfTheAuxMapIsSet) {
  Rig rig(markedRom(), CecModel::Cec2000);
  rig.write(0xC003, 0);  // 辅存读开
  EXPECT_EQ(rig.read(0x8000), U35_LOW_MARK) << "CEC 模式下辅存读开关选 ROM";
  rig.write(0xC071, 0x83);  // 位 7 为 1：仍是 CEC 模式
  EXPECT_FALSE(rig.board.iieMode());
  EXPECT_EQ(rig.read(0x8000), U35_LOW_MARK);
}

TEST(CecBoard, Cec2000IieModeRoutesReadsAndWritesToTheSelectedAuxBank) {
  Rig rig(markedRom(), CecModel::Cec2000);
  rig.write(0xC071, 0x00);  // IIe 兼容模式，体 0
  ASSERT_TRUE(rig.board.iieMode());
  rig.write(0xC005, 0);  // 辅存写开
  rig.write(0x8000, 0xA0);
  EXPECT_EQ(rig.board.aux()[0x8000], 0xA0) << "写进体 0 的辅存";
  rig.write(0xC071, 0x01);
  rig.write(0x8000, 0xA1);
  EXPECT_EQ(rig.board.aux()[CecBoard::AUX_BANK_SIZE + 0x8000], 0xA1) << "写进体 1";
  rig.write(0xC004, 0);  // 辅存写关：写主存
  rig.write(0x8000, 0x11);
  EXPECT_EQ(rig.board.ram()[0x8000], 0x11);
  EXPECT_EQ(rig.read(0x8000), 0x11) << "辅存读开关关时读主存，不再是 ROM";
  rig.write(0xC003, 0);  // 辅存读开
  EXPECT_EQ(rig.read(0x8000), 0xA1) << "体 1";
  rig.write(0xC071, 0x00);
  EXPECT_EQ(rig.read(0x8000), 0xA0) << "体 0";
}

TEST(CecBoard, Cec2000AuxBanksFourAndAboveDoNotExist) {
  Rig rig(markedRom(), CecModel::Cec2000);
  rig.write(0xC005, 0);  // 辅存写开
  rig.write(0xC003, 0);  // 辅存读开
  rig.write(0xC071, 0x00);
  rig.write(0xBFFF, 0x12);
  rig.write(0xC071, 0x04);
  rig.write(0xBFFF, 0xFF);
  EXPECT_EQ(rig.board.locateRead(0xBFFF).kind, CecBoard::Location::Kind::None);
  EXPECT_EQ(rig.board.read(0xBFFF).drivenMask, 0) << "没有的体读到总线上最近的值";
  rig.write(0xC071, 0x00);
  EXPECT_EQ(rig.read(0xBFFF), 0x12) << "写到没有的体被丢弃，没有串到体 0";
}

TEST(CecBoard, Cec2000IieModeAltZeroPageAndEightyStoreChooseTheBank) {
  Rig rig(markedRom(), CecModel::Cec2000);
  rig.write(0xC071, 0x00);
  rig.write(0x0010, 0x01);
  rig.write(0xC009, 0);  // 辅助零页开
  rig.write(0x0010, 0x02);
  EXPECT_EQ(rig.board.ram()[0x0010], 0x01);
  EXPECT_EQ(rig.board.aux()[0x0010], 0x02) << "辅助零页把 $0000-$01FF 切到辅存";
  EXPECT_EQ(rig.read(0x0010), 0x02);
  rig.write(0xC008, 0);
  // 80 列存储开：$0400-$07FF 的读写都由第 2 页开关选。
  rig.write(0xC001, 0);
  rig.write(0xC055, 0);  // 第 2 页
  rig.write(0x0400, 0x33);
  EXPECT_EQ(rig.board.aux()[0x0400], 0x33);
  rig.write(0xC054, 0);  // 第 1 页
  rig.write(0x0400, 0x44);
  EXPECT_EQ(rig.board.ram()[0x0400], 0x44);
  // $2000-$3FFF 在第 2 页且高分辨率时才选辅存。
  rig.write(0xC055, 0);
  rig.write(0x2000, 0x55);
  EXPECT_EQ(rig.board.ram()[0x2000], 0x55) << "没有高分辨率时仍在主存";
  rig.write(0xC057, 0);
  rig.write(0x2000, 0x66);
  EXPECT_EQ(rig.board.aux()[0x2000], 0x66);
}

TEST(CecBoard, Cec2000IieModeLanguageCardHasAnAuxiliaryStorage) {
  Rig rig(markedRom(), CecModel::Cec2000);
  rig.write(0xC071, 0x00);
  rig.read(0xC083);  // 读 RAM、bank 2、写允许
  rig.write(0xD000, 0x5A);
  EXPECT_EQ(rig.board.languageCard()[0x1000], 0x5A);
  rig.write(0xC009, 0);  // 辅助零页开
  EXPECT_EQ(rig.board.locateRead(0xD000).kind, CecBoard::Location::Kind::AuxLanguageCard);
  rig.write(0xD000, 0x6B);
  EXPECT_EQ(rig.board.auxLanguageCard()[0x1000], 0x6B);
  EXPECT_EQ(rig.board.languageCard()[0x1000], 0x5A) << "主存的语言卡存储不受影响";
  EXPECT_EQ(rig.read(0xD000), 0x6B);
  // 回到 CEC 模式：辅助零页开时读汉字程序 ROM。
  rig.write(0xC071, 0xFF);
  EXPECT_EQ(rig.read(0xD000), U35_HIGH_MARK);
}

TEST(CecBoard, Cec2000VideoModeFollowsEightyColumnsDoubleHiresAndTheEightyStoreSwitch) {
  Rig rig(markedRom(), CecModel::Cec2000);
  EXPECT_FALSE(rig.board.videoMode().column80);
  EXPECT_FALSE(rig.board.videoMode().doubleHires) << "复位后双倍高分辨率开关是关的";
  rig.write(0xC00D, 0);
  EXPECT_TRUE(rig.board.videoMode().column80);
  rig.write(0xC05E, 0);
  EXPECT_TRUE(rig.board.videoMode().doubleHires);
  EXPECT_EQ(rig.read(0xC07F), 0x80) << "读 $C07F 得双倍高分辨率开关";
  rig.write(0xC05F, 0);
  EXPECT_FALSE(rig.board.videoMode().doubleHires);
  rig.write(0xC00C, 0);
  EXPECT_FALSE(rig.board.videoMode().column80);
  // 80 列存储开时第 2 页开关只选存储，显示页不变。
  rig.write(0xC055, 0);
  EXPECT_TRUE(rig.board.videoMode().page2);
  rig.write(0xC001, 0);
  EXPECT_FALSE(rig.board.videoMode().page2);
  EXPECT_TRUE(rig.board.switches().page2) << "开关本身仍是开的";
}

TEST(CecBoard, Cec2000IoUdisFreezesTheAnnunciatorsButNotTheDoubleHiresSwitch) {
  Rig rig(markedRom(), CecModel::Cec2000);
  rig.write(0xC059, 0);  // 信号 0 开
  EXPECT_TRUE(rig.board.switches().annunciators[0]);
  rig.write(0xC07F, 0);  // IOUDIS 开
  EXPECT_EQ(rig.read(0xC07E), 0x80);
  rig.write(0xC058, 0);
  EXPECT_TRUE(rig.board.switches().annunciators[0]) << "IOUDIS 开时信号输出不再改变";
  rig.write(0xC05E, 0);
  EXPECT_TRUE(rig.board.videoMode().doubleHires);
  rig.write(0xC07E, 0);  // IOUDIS 关
  EXPECT_EQ(rig.read(0xC07E), 0x00);
  rig.write(0xC058, 0);
  EXPECT_FALSE(rig.board.switches().annunciators[0]);
}

TEST(CecBoard, Cec2000ReadsTheVideoAuxByteFromTheSelectedBank) {
  Rig rig(markedRom(), CecModel::Cec2000);
  rig.write(0xC071, 0x00);
  rig.board.aux()[0x0400] = 0x41;
  rig.board.aux()[CecBoard::AUX_BANK_SIZE + 0x0400] = 0x42;
  EXPECT_EQ(rig.board.readVideoAuxByte(0x0400), 0x41);
  rig.write(0xC071, 0x01);
  EXPECT_EQ(rig.board.readVideoAuxByte(0x0400), 0x42);
  rig.write(0xC071, 0x07);
  EXPECT_EQ(rig.board.readVideoAuxByte(0x0400), 0x00) << "没有的体读 0";
}

TEST(CecBoard, CecEAndCec2000ReadThePrinterCardDriverFromRomWhileCecIHasItsRewrittenOne) {
  Rig cec1;
  EXPECT_EQ(cec1.board.locateRead(0xC100).kind, CecBoard::Location::Kind::PrinterRom);
  Rig cece(markedRom(), CecModel::CecE);
  EXPECT_EQ(cece.board.locateRead(0xC100).kind, CecBoard::Location::Kind::Rom);
  EXPECT_EQ(cece.read(0xC100), U35_HIGH_MARK);
  Rig cec2000(markedRom(), CecModel::Cec2000);
  EXPECT_EQ(cec2000.read(0xC100), U35_HIGH_MARK);
  // 状态寄存器是硬件，三个型号都有。
  cece.port.busyLevel = false;
  EXPECT_EQ(cece.read(0xC1C4), 0x80);
}

}  // namespace