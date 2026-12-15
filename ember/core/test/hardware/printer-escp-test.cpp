/*
 * ------------------------------------------------------------------------
 * 名称：printer-escp-test.cpp
 * 说明：虚拟针式打印机的测试：ESC @ 开始一页、9 针与 24 针位图的画点位置与点的形状、
 *       固定密度的位图、行距与进纸、回车与打印头回左端、内置字模打字与字距、
 *       不处理的命令只读完参数、各种输出时机（FF、复位、
 *       退纸、写满一张纸）、空闲时停在撕纸位置与接着打印，
 *       复位线不退纸、跨过撕纸孔的点落在下一张、页长与跳过撕纸孔、纸宽与可打印宽度、
 *       空白页不输出、状态线、不接打印机、9 针机不认 24 针密度、24 针机的行距单位。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：输出方用假的，记下收到的每一页；页是 1 位每像素的位图，720 点/英寸。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "logic/hardware/printer-escp/printer-escp.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::PrinterEscp;

constexpr hw::MasterTime TIMEOUT = 1000000;

class RecordingOutput final : public hw::PrinterOutput {
 public:
  void outputPage(hw::PrintedPage page) override { pages.push_back(std::move(page)); }
  [[nodiscard]] hw::PrinterModel model() const override { return chosen; }
  [[nodiscard]] hw::PrinterPaper paper() const override { return paperChoice; }
  std::vector<hw::PrintedPage> pages;
  /** 用户选的打印机；多数用例用 9 针，行距以 1/216 英寸计。 */
  hw::PrinterModel chosen{hw::PrinterModel::NinePin};
  hw::PrinterPaper paperChoice{hw::PrinterPaper::Narrow};
};

/** 页上的一个点是不是黑的。 */
bool ink(const hw::PrintedPage& page, int x, int y) {
  const int rowBytes = (static_cast<int>(page.width) + 7) / 8;
  return (page.rows[static_cast<std::size_t>(y) * rowBytes + static_cast<std::size_t>(x / 8)] & (0x80 >> (x % 8))) != 0;
}

/** 页上黑点的个数。 */
int inkCount(const hw::PrintedPage& page) {
  int count = 0;
  for (const std::uint8_t byte : page.rows) {
    for (int bit = 0; bit < 8; ++bit) count += (byte >> bit) & 1;
  }
  return count;
}

struct Bench {
  Bench() : printer(scheduler, output, TIMEOUT) {}

  void send(std::initializer_list<std::uint8_t> bytes) {
    for (const std::uint8_t byte : bytes) printer.writeData(byte);
  }

  void reset() { send({0x1B, '@'}); }

  /** 在打印头当前位置打一个点（ESC * 0：60 点/英寸、8 针，只打最上面一根针）。 */
  void dot() { send({0x1B, '*', 0, 1, 0, 0x80}); }

  /** 换页并取出第一页。 */
  const hw::PrintedPage& firstPage() {
    send({0x0C});
    return output.pages.at(0);
  }

  MasterScheduler scheduler;
  RecordingOutput output;
  PrinterEscp printer;
};

constexpr int LEFT = PrinterEscp::LEFT_MARGIN;
constexpr int TOP = PrinterEscp::TOP_MARGIN;

TEST(PrinterEscp, StatusLinesShowAnOnlinePrinterWithPaper) {
  Bench bench;
  EXPECT_TRUE(bench.printer.ack());
  EXPECT_FALSE(bench.printer.paperOut());
  EXPECT_TRUE(bench.printer.select());
  EXPECT_FALSE(bench.printer.error());
  EXPECT_TRUE(bench.printer.busyN());
}

TEST(PrinterEscp, WithoutAPrinterTheStatusLinesShowNoPaperAndDataIsIgnored) {
  Bench bench;
  bench.output.chosen = hw::PrinterModel::None;
  EXPECT_FALSE(bench.printer.attached());
  EXPECT_TRUE(bench.printer.paperOut());
  EXPECT_FALSE(bench.printer.busyN());
  bench.send({0x1B, '*', 0, 1, 0, 0x80});
  bench.printer.setReset(true);
  EXPECT_FALSE(bench.printer.pageOpen());
  EXPECT_FALSE(bench.printer.pageHasContent());
  EXPECT_TRUE(bench.output.pages.empty());
}

TEST(PrinterEscp, ANinePinPrinterDropsTwentyFourPinBitmapsWithTheirData) {
  Bench bench;
  bench.reset();
  /* ESC * 32 整条命令被丢弃，三个数据字节不当作文字或命令。 */
  bench.send({0x1B, '*', 32, 1, 0, 0x80, 0x01, 0x80});
  EXPECT_FALSE(bench.printer.pageHasContent());
}

TEST(PrinterEscp, ATwentyFourPinPrinterCountsLineSpacingInOneHundredEightiethsOfAnInch) {
  Bench bench;
  bench.output.chosen = hw::PrinterModel::TwentyFourPin;
  bench.reset();
  bench.dot();
  bench.send({0x1B, '3', 30});  /* 行距 30/180 英寸 = 120 像素 */
  bench.send({0x0A});
  bench.dot();
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP + 120));
  EXPECT_FALSE(ink(page, LEFT, TOP + 60));
}

TEST(PrinterEscp, ANinePinPrinterCountsLineSpacingInTwoHundredSixteenthsOfAnInch) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '3', 24});  /* 行距 24/216 英寸 = 80 像素 */
  bench.dot();
  bench.send({0x0A});
  bench.dot();
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP + 80));
}

TEST(PrinterEscp, WithAutoLineFeedTheCarriageReturnAlsoMovesThePaperUpOneLine) {
  Bench bench;
  bench.printer.setAutoLineFeed(true);
  bench.reset();
  bench.send({0x1B, '3', 24});  /* 行距 24/216 英寸 = 80 像素 */
  bench.dot();
  bench.send({0x0D});
  bench.dot();
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP));
  EXPECT_TRUE(ink(page, LEFT, TOP + 80));
}

TEST(PrinterEscp, WithoutAutoLineFeedTheCarriageReturnOnlyMovesThePrintHeadBack) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '3', 24});
  bench.dot();
  bench.send({0x0D});
  bench.dot();
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_FALSE(ink(page, LEFT, TOP + 80));
}

TEST(PrinterEscp, ABlankPageIsNotOutput) {
  Bench bench;
  bench.reset();
  EXPECT_TRUE(bench.printer.pageOpen());
  bench.send({0x0C});
  EXPECT_FALSE(bench.printer.pageHasContent());
  EXPECT_TRUE(bench.output.pages.empty());
  EXPECT_EQ(bench.printer.pagesOutput(), 0U);
}

TEST(PrinterEscp, NineNeedleBitmapDrawsColumnsAtTheirPhysicalSpacingAndIsOutputOnFormFeed) {
  Bench bench;
  bench.reset();
  /* ESC * 0 n=2：60 点/英寸（列距 12 像素）、针距 1/72 英寸（10 像素），最高位在上。 */
  bench.send({0x1B, '*', 0, 2, 0, 0x81, 0x40});
  EXPECT_TRUE(bench.printer.pageHasContent());
  EXPECT_TRUE(bench.output.pages.empty()) << "没有收到换页之前不输出";
  bench.send({0x0C});
  ASSERT_EQ(bench.output.pages.size(), 1U);
  const hw::PrintedPage& page = bench.output.pages[0];
  EXPECT_EQ(page.width, 6120U) << "窄行连续纸宽 8.5 英寸";
  EXPECT_EQ(page.height, 7920U) << "默认页长 11 英寸";
  EXPECT_TRUE(ink(page, LEFT, TOP));
  EXPECT_TRUE(ink(page, LEFT, TOP + 70));
  EXPECT_TRUE(ink(page, LEFT + 12, TOP + 10));
  EXPECT_FALSE(ink(page, LEFT, TOP + 35)) << "中间的针没有打";
  EXPECT_EQ(bench.printer.pagesOutput(), 1U);
  EXPECT_FALSE(bench.printer.pageHasContent());
}

TEST(PrinterEscp, AnEightPinBitmapOnATwentyFourPinPrinterFiresThreePinsPerDotSoStrokesAreSolid) {
  Bench nine;
  nine.reset();
  nine.send({0x1B, '*', 0, 1, 0, 0xC0});  /* 上面两个点，9 针机针距 10 像素 */
  const hw::PrintedPage& ninePage = nine.firstPage();
  EXPECT_TRUE(ink(ninePage, LEFT, TOP));
  EXPECT_TRUE(ink(ninePage, LEFT, TOP + 10));
  Bench twentyFour;
  twentyFour.output.chosen = hw::PrinterModel::TwentyFourPin;
  twentyFour.reset();
  twentyFour.send({0x1B, '*', 0, 1, 0, 0xC0});  /* 同样的两个点，24 针机的 8 针位图针距 12 像素 */
  const hw::PrintedPage& page = twentyFour.firstPage();
  for (int y = 0; y <= 12 + 8; ++y) EXPECT_TRUE(ink(page, LEFT, TOP + y)) << "每个点用 3 根针（隔 4 像素）打，纵向连成实心：" << y;
  EXPECT_FALSE(ink(page, LEFT, TOP + 12 + 8 + 6)) << "第三个点没有打";
}

TEST(PrinterEscp, ANinePinDotIsLargerThanATwentyFourPinDot) {
  Bench nine;
  nine.reset();
  nine.dot();
  const int nineCount = inkCount(nine.firstPage());
  Bench twentyFour;
  twentyFour.output.chosen = hw::PrinterModel::TwentyFourPin;
  twentyFour.reset();
  twentyFour.send({0x1B, '*', 32, 1, 0, 0x80, 0, 0});  /* 24 针位图里只打最上面一根针 */
  const hw::PrintedPage& page = twentyFour.firstPage();
  EXPECT_EQ(nineCount, 57) << "半径约 4.2 像素的圆点";
  EXPECT_EQ(inkCount(page), 21) << "半径约 2.7 像素的圆点";
  EXPECT_TRUE(ink(page, LEFT + 2, TOP));
  EXPECT_FALSE(ink(page, LEFT + 3, TOP));
  EXPECT_FALSE(ink(page, LEFT + 2, TOP + 2)) << "圆点的四角是空的";
}

TEST(PrinterEscp, TwentyFourNeedleBitmapUsesThreeBytesPerColumnAtOneEightiethPitch) {
  Bench bench;
  bench.output.chosen = hw::PrinterModel::TwentyFourPin;
  bench.reset();
  /* ESC * 32 n=1：一列 3 个字节，从上到下 24 根针，针距 4 像素。 */
  bench.send({0x1B, '*', 32, 1, 0, 0x80, 0x01, 0x80});
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP));
  EXPECT_TRUE(ink(page, LEFT, TOP + 15 * 4));
  EXPECT_TRUE(ink(page, LEFT, TOP + 16 * 4));
  EXPECT_FALSE(ink(page, LEFT, TOP + 8 * 4));
}

TEST(PrinterEscp, TwentyFourPinColumnsAtOneEightiethDensityAreFourPixelsApart) {
  Bench bench;
  bench.output.chosen = hw::PrinterModel::TwentyFourPin;
  bench.reset();
  /* ESC * 39 n=2：180 点/英寸，两列各只打最上面一根针。 */
  bench.send({0x1B, '*', 39, 2, 0, 0x80, 0, 0, 0x80, 0, 0});
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP));
  EXPECT_TRUE(ink(page, LEFT + 4, TOP));
  EXPECT_FALSE(ink(page, LEFT + 8, TOP));
}

TEST(PrinterEscp, FixedDensityCommandsUseTheirOwnColumnSpacing) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, 'L', 2, 0, 0x80, 0x80});  /* 120 点/英寸：列距 6 像素 */
  bench.send({0x1B, 'Z', 2, 0, 0x80, 0x80});  /* 240 点/英寸：列距 3 像素，接在后面 */
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT + 6, TOP));
  EXPECT_TRUE(ink(page, LEFT + 12 + 3, TOP));
  EXPECT_FALSE(ink(page, LEFT + 12 + 9, TOP));
}

TEST(PrinterEscp, AfterABitmapStripThePrintHeadStaysAtTheRightEnd) {
  Bench bench;
  bench.reset();
  bench.dot();
  bench.dot();
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP));
  EXPECT_TRUE(ink(page, LEFT + 12, TOP)) << "第二段接在第一段后面";
}

TEST(PrinterEscp, CarriageReturnBringsThePrintHeadBackToTheLeft) {
  Bench bench;
  bench.reset();
  bench.dot();
  bench.send({0x0D});
  bench.dot();
  EXPECT_EQ(inkCount(bench.firstPage()), 57) << "两次落在同一个位置";
}

TEST(PrinterEscp, LineFeedMovesDownByTheLineSpacingAndReturnsThePrintHeadToTheLeft) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '*', 0, 2, 0, 0x80, 0x80});  /* 上一行：占两列 */
  bench.send({0x0A});                             /* 默认行距 1/6 英寸 = 120 像素 */
  bench.dot();
  bench.send({0x1B, '3', 36});                    /* 行距 36/216 英寸 = 120 像素 */
  bench.send({0x0A});
  bench.dot();
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP + 120)) << "换行后从最左边的列开始";
  EXPECT_TRUE(ink(page, LEFT, TOP + 240));
  EXPECT_FALSE(ink(page, LEFT + 12, TOP + 120));
}

TEST(PrinterEscp, ResetCommandRestoresTheDefaultLineSpacing) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '3', 24});
  bench.reset();
  bench.dot();
  bench.send({0x0A});
  bench.dot();
  EXPECT_TRUE(ink(bench.firstPage(), LEFT, TOP + 120));
}

TEST(PrinterEscp, AdvanceMovesThePaperByTheGivenUnits) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, 'J', 108});  /* 进纸 108/216 英寸 = 360 像素 */
  bench.dot();
  EXPECT_TRUE(ink(bench.firstPage(), LEFT, TOP + 360));
}

TEST(PrinterEscp, HeadLeftCommandMovesToTheLeftEdge) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '*', 0, 1, 0, 0x00});  /* 空白的一列，打印头右移 12 像素 */
  bench.send({0x1B, '<'});
  bench.dot();
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP));
  EXPECT_FALSE(ink(page, LEFT + 12, TOP));
}

TEST(PrinterEscp, AbsoluteAndRelativePositionCommandsMoveThePrintHeadHorizontally) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '$', 5, 0});  /* 离左边距 5/60 英寸 = 60 像素 */
  bench.dot();                    /* 打完后打印头在 72 像素处 */
  bench.send({0x1B, '\\', 10, 0});  /* 9 针机向右 10/120 英寸 = 60 像素 */
  bench.dot();
  bench.send({0x1B, '\\', 0xF6, 0xFF});  /* -10：向左 60 像素 */
  bench.dot();
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT + 60, TOP));
  EXPECT_TRUE(ink(page, LEFT + 72 + 60, TOP));
  EXPECT_TRUE(ink(page, LEFT + 72 + 60 + 12 - 60, TOP));
}

TEST(PrinterEscp, PrintableCharactersAreDrawnFromTheBuiltInFont) {
  Bench bench;
  bench.reset();
  /* '!' 的第一行是 0x18：字形的第 3、4 列；10 字符/英寸，每个字形列 7 像素，字形左移 7 像素。 */
  bench.send({'!', ' ', '!'});
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT + 7 + 3 * 7, TOP));
  EXPECT_TRUE(ink(page, LEFT + 7 + 4 * 7, TOP));
  EXPECT_FALSE(ink(page, LEFT + 7 + 2 * 7, TOP));
  EXPECT_FALSE(ink(page, LEFT + 72 + 7 + 3 * 7, TOP)) << "空格后面的字符在两个字符宽度之后";
  EXPECT_TRUE(ink(page, LEFT + 144 + 7 + 3 * 7, TOP));
}

TEST(PrinterEscp, TextAfterABitmapStripIsPrintedAtTheStripEnd) {
  Bench bench;
  bench.output.chosen = hw::PrinterModel::TwentyFourPin;
  bench.reset();
  bench.send({0x1B, '*', 39, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});  /* 三列空白（9 个字节），每列 4 像素 */
  bench.send({'!'});
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT + 12 + 7 + 3 * 7, TOP));
  EXPECT_FALSE(ink(page, LEFT + 7 + 3 * 7, TOP)) << "没有回到左端";
}

TEST(PrinterEscp, ATwentyFourPinPrinterPrintsTextWithMoreDotsThanANinePinPrinter) {
  Bench nine;
  nine.reset();
  nine.send({'!'});
  const int nineCount = inkCount(nine.firstPage());
  Bench twentyFour;
  twentyFour.output.chosen = hw::PrinterModel::TwentyFourPin;
  twentyFour.reset();
  twentyFour.send({'!'});
  const hw::PrintedPage& page = twentyFour.firstPage();
  EXPECT_GT(nineCount, 0);
  EXPECT_NE(inkCount(page), nineCount) << "两种打印机的字形不同";
  EXPECT_TRUE(ink(page, LEFT + 7 + 3 * 7, TOP + 4)) << "24 针机每个字模行占 2 到 3 根针";
}

TEST(PrinterEscp, PitchCommandsAndCondensedModeChangeTheCharacterWidth) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, 'M', '!', '!'});  /* 12 字符/英寸：60 像素，每个字形列 6 像素，字形左移 6 像素 */
  bench.send({0x0F, '!'});            /* 窄体字：60 * 7 / 12 = 35 像素，每个字形列 3 像素，字形左移 4 像素 */
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT + 6 + 3 * 6, TOP));
  EXPECT_TRUE(ink(page, LEFT + 60 + 6 + 3 * 6, TOP));
  EXPECT_TRUE(ink(page, LEFT + 120 + 4 + 3 * 3, TOP));
}

TEST(PrinterEscp, BackspaceAndTabMoveByCharacterWidths) {
  Bench bench;
  bench.reset();
  bench.send({'!', 0x08, '!'});  /* 退一格再打：两个字符重叠，点数与一个字符相同 */
  EXPECT_TRUE(bench.printer.pageHasContent());
  bench.send({0x09, '!'});       /* 制表位在第 8 个字符之后 */
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT + 8 * 72 + 7 + 3 * 7, TOP));
}

TEST(PrinterEscp, UnhandledEscCommandsReadTheirParametersWithoutPrintingThem) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '-', '1'});                /* 下划线开关：一个参数 */
  bench.send({0x1B, 'c', 0, 1});               /* 横向移动单位：两个参数 */
  bench.send({0x1B, '(', 'U', 1, 0, 'A'});     /* 扩展命令：三个字节的头加 1 个数据字节 */
  bench.send({0x1B, 'D', 8, 16, 0});           /* 制表位列表以 0 结束 */
  EXPECT_FALSE(bench.printer.pageHasContent());
  bench.send({'Z'});
  EXPECT_TRUE(bench.printer.pageHasContent());
}

TEST(PrinterEscp, ResetCommandWhileAPageIsOpenKeepsThePage) {
  Bench bench;
  bench.reset();
  bench.dot();
  bench.reset();
  EXPECT_TRUE(bench.printer.pageHasContent()) << "ESC @ 不丢弃已经画的内容";
  bench.send({0x0C});
  EXPECT_EQ(bench.output.pages.size(), 1U);
}

TEST(PrinterEscp, DrawingWithoutAnEscResetOpensAPage) {
  Bench bench;
  bench.send({0x1B, '*', 0, 1, 0, 0xFF});
  const hw::PrintedPage& page = bench.firstPage();
  EXPECT_TRUE(ink(page, LEFT, TOP));
}

TEST(PrinterEscp, WhenIdleThePaperStopsAtTheTearOffPositionAndPrintingContinuesOnTheSamePage) {
  Bench bench;
  bench.reset();
  bench.dot();
  bench.scheduler.advance(TIMEOUT - 1);
  EXPECT_TRUE(bench.output.pages.empty());
  bench.scheduler.advance(2);
  ASSERT_EQ(bench.output.pages.size(), 1U);
  EXPECT_FALSE(bench.output.pages[0].continued);
  EXPECT_TRUE(bench.printer.pageSaved()) << "这一页没有结束";
  bench.scheduler.advance(TIMEOUT * 3);
  EXPECT_EQ(bench.output.pages.size(), 1U) << "没有新内容时不再输出";
  bench.send({0x0A});
  bench.dot();
  EXPECT_FALSE(bench.printer.pageSaved());
  bench.scheduler.advance(TIMEOUT + 1);
  ASSERT_EQ(bench.output.pages.size(), 2U);
  const hw::PrintedPage& again = bench.output.pages[1];
  EXPECT_TRUE(again.continued) << "同一页的再次输出";
  EXPECT_TRUE(ink(again, LEFT, TOP));
  EXPECT_TRUE(ink(again, LEFT, TOP + 120));
  EXPECT_EQ(bench.printer.pagesOutput(), 1U);
  bench.printer.flushPage();
  EXPECT_EQ(bench.output.pages.size(), 2U) << "内容都已输出的页退纸时不再保存";
  EXPECT_FALSE(bench.printer.pageOpen());
}

TEST(PrinterEscp, EveryByteRestartsTheTimeout) {
  Bench bench;
  bench.reset();
  bench.dot();
  bench.scheduler.advance(TIMEOUT - 10);
  bench.send({0x0D});
  bench.scheduler.advance(TIMEOUT - 10);
  EXPECT_TRUE(bench.output.pages.empty());
  bench.scheduler.advance(20);
  EXPECT_EQ(bench.output.pages.size(), 1U);
}

TEST(PrinterEscp, TheResetLineRestoresTheDefaultsWithoutEjectingThePaper) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '3', 24});
  bench.dot();
  bench.printer.setReset(true);
  bench.printer.setReset(false);
  EXPECT_TRUE(bench.output.pages.empty()) << "复位线不退纸";
  EXPECT_TRUE(bench.printer.pageHasContent());
  bench.send({0x0A});
  bench.dot();
  EXPECT_TRUE(ink(bench.firstPage(), LEFT, TOP + 120)) << "行距恢复成默认的 1/6 英寸";
}

TEST(PrinterEscp, ResettingThePrinterOutputsTheOpenPage) {
  Bench bench;
  bench.reset();
  bench.dot();
  bench.printer.reset();
  EXPECT_EQ(bench.output.pages.size(), 1U);
  EXPECT_FALSE(bench.printer.pageOpen());
}

TEST(PrinterEscp, FlushPageOutputsOnlyWhenThereIsContent) {
  Bench bench;
  bench.reset();
  bench.printer.flushPage();
  EXPECT_TRUE(bench.output.pages.empty()) << "没有内容时不输出";
  bench.dot();
  bench.printer.flushPage();
  EXPECT_EQ(bench.output.pages.size(), 1U);
  EXPECT_EQ(bench.printer.pagesOutput(), 1U);
}

TEST(PrinterEscp, AFullSheetIsOutputAndPrintingContinuesOnTheNextSheet) {
  Bench bench;
  bench.reset();
  bench.dot();
  bench.send({0x1B, '3', 216});  /* 行距 1 英寸 = 720 像素 */
  for (int line = 0; line < 13; ++line) {
    bench.send({0x0A});
    bench.dot();
  }
  ASSERT_EQ(bench.output.pages.size(), 1U) << "一张纸写满时先输出";
  EXPECT_TRUE(bench.printer.pageHasContent()) << "下一张上有后面的内容";
  const hw::PrintedPage& first = bench.output.pages[0];
  EXPECT_TRUE(ink(first, LEFT, TOP));
  EXPECT_TRUE(ink(first, LEFT, TOP + 720 * 10));
  bench.send({0x0C});
  const hw::PrintedPage& second = bench.output.pages.at(1);
  EXPECT_TRUE(ink(second, LEFT, TOP + 720 * 11 - 7920)) << "走过撕纸孔的距离保留在下一张上";
  EXPECT_TRUE(ink(second, LEFT, TOP + 720 * 13 - 7920));
}

TEST(PrinterEscp, DotsBelowThePerforationLandOnTheNextSheet) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '3', 216});
  for (int line = 0; line < 10; ++line) bench.send({0x0A});
  bench.send({0x1B, 'J', 110});  /* 110/216 英寸 = 367 像素：最上面的针离撕纸孔 7 像素 */
  bench.send({0x1B, '*', 0, 1, 0, 0xC0});  /* 上两根针，针距 10 像素 */
  bench.printer.flushPage();
  ASSERT_EQ(bench.output.pages.size(), 2U) << "退纸时下一张上的部分也输出";
  EXPECT_TRUE(ink(bench.output.pages[0], LEFT, 7913));
  EXPECT_TRUE(ink(bench.output.pages[1], LEFT, 3)) << "第二根针落在下一张纸上，没有丢弃";
}

TEST(PrinterEscp, PageLengthCommandSetsTheSheetHeight) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, 'C', 0, 2});  /* 页长 2 英寸 = 1440 像素 */
  bench.send({0x1B, '3', 216});
  bench.dot();
  bench.send({0x0A});
  bench.dot();
  bench.send({0x0A});
  bench.dot();
  bench.printer.flushPage();
  ASSERT_EQ(bench.output.pages.size(), 2U);
  EXPECT_EQ(bench.output.pages[0].height, 1440U);
  EXPECT_TRUE(ink(bench.output.pages[0], LEFT, TOP + 720));
  EXPECT_TRUE(ink(bench.output.pages[1], LEFT, TOP));
}

TEST(PrinterEscp, SkipOverPerforationJumpsToTheNextTopOfForm) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, 'N', 2});  /* 页底留 2 行 = 240 像素 */
  bench.dot();
  for (int line = 0; line < 62; ++line) bench.send({0x0A});  /* 离撕纸孔 346 + 7440 = 7786 像素，进入页底留出的部分 */
  bench.dot();
  bench.printer.flushPage();
  ASSERT_EQ(bench.output.pages.size(), 2U);
  EXPECT_TRUE(ink(bench.output.pages[1], LEFT, TOP)) << "跳到下一张的页首";
}

TEST(PrinterEscp, WidePaperIsOnlyUsedByATwentyFourPinPrinter) {
  Bench nine;
  nine.output.paperChoice = hw::PrinterPaper::Wide;
  nine.dot();
  EXPECT_EQ(nine.firstPage().width, 6120U);
  Bench wide;
  wide.output.chosen = hw::PrinterModel::TwentyFourPin;
  wide.output.paperChoice = hw::PrinterPaper::Wide;
  wide.dot();
  EXPECT_EQ(wide.firstPage().width, 10080U) << "宽行纸宽 14 英寸";
}

TEST(PrinterEscp, BitmapColumnsBeyondThePrintableWidthAreDropped) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '$', 0xE0, 0x01});  /* 480/60 英寸 = 8 英寸，右边界 */
  bench.dot();
  EXPECT_FALSE(bench.printer.pageHasContent());
}

TEST(PrinterEscp, TextThatDoesNotFitOnTheLineWrapsToTheNextLine) {
  Bench bench;
  bench.reset();
  bench.send({0x1B, '$', 0xDF, 0x01});  /* 479/60 英寸，只剩 12 像素 */
  bench.send({'!'});
  EXPECT_TRUE(ink(bench.firstPage(), LEFT + 7 + 3 * 7, TOP + 120));
}


/* 【Web 移植补丁】网页的走纸动效由 headOffsetPixels 驱动（见 PrinterControl）。
   它必须随行数单调增长，换页后归零 —— 归零表示换了一张纸、纸上的孔位从头滚。 */
TEST(PrinterEscpWebPaperFeed, HeadOffsetGrowsWithLinesAndResetsOnFormFeed) {
  MasterScheduler scheduler;
  RecordingOutput output;
  PrinterEscp printer(scheduler, output, TIMEOUT);

  auto send = [&printer](std::initializer_list<std::uint8_t> bytes) {
    for (const std::uint8_t byte : bytes) printer.writeData(byte);
  };

  send({0x1B, '@'});
  EXPECT_EQ(printer.headOffsetPixels(), 0) << "刚开页时打印头应停在页首";

  for (int line = 0; line < 5; ++line) {
    send({'H'});
    send({'\n'});
  }
  const int afterFive = printer.headOffsetPixels();
  EXPECT_GT(afterFive, 0) << "打印并换行后打印头必须已经下行";
  EXPECT_EQ(afterFive % 120, 0) << "9 针机默认行距 120 像素，五行应恰好是 120 的倍数";

  for (int line = 0; line < 5; ++line) send({'\n'});
  EXPECT_EQ(printer.headOffsetPixels(), afterFive * 2) << "再走五行，位移应线性增加到两倍";

  send({0x0C});
  EXPECT_EQ(printer.headOffsetPixels(), 0) << "换页后纸是新的一张，位移必须归零";
}

}  /* namespace */
