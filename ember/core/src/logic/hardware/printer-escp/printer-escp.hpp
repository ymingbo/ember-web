/*
 * ------------------------------------------------------------------------
 * 名称：printer-escp.hpp
 * 说明：虚拟针式打印机模块（Epson ESC/P 子集）：接在并口上，
 *       收到的字节被画成连续纸上的黑白页，输出给输出方（保存成图片），不连接真实打印机。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：命令：ESC @ 复位并开始一页、ESC * 选点密度并打印位图、
 *       ESC K、L、Y、Z 固定密度的位图、ESC 3 与 ESC A 设置行距、ESC 0、1、2 固定行距、
 *       ESC J 进纸、ESC P、M、g 选字距、ESC < 打印头回左端、ESC $ 与 ESC \ 横向定位、
 *       SI 与 DC2 开关窄体字、BS、HT、CR、LF（下移一个行距，
 *       同时打印头回左端）、FF（走到下一张纸的页首）、
 *       ESC C 设置页长（n 行或 ESC C 0 n 英寸，不改变撕纸孔的位置）、
 *       ESC N 跳过撕纸孔（页底留 n 行）、ESC O 取消跳过；
 *       可打印字符（$20-$7E）用内置的 8×8 字模放大后打印，
 *       字距默认 10 字符/英寸，一行放不下时先回车换行再打；
 *       其余命令只按参数个数读完后忽略，不会把参数当成文字；
 *       收到数据时没有页就开一页（不要求先有 ESC @）；
 *       纸：折叠连续纸，按 720 点/英寸画成 1 位图；窄行纸宽 8.5 英寸（6120 像素）、可打印 8 英寸，
 *       宽行纸（只有 24 针机认）宽 14 英寸（10080 像素）、
 *       可打印 13.6 英寸；左边距 180、页首离撕纸孔 346 像素；
 *       页长默认 11 英寸（7920 像素），ESC @ 恢复默认；位图超出可打印宽度的列丢弃；
 *       一张纸写满时先输出再接着画下一张，
 *       打印头跨过撕纸孔时落在撕纸孔以下的点画在下一张纸上，不丢弃；
 *       位置都以 720 点/英寸的像素计：打印头 x、y 是像素数，位图每列、每根针、每个字符
 *       都按真实间距落在页上，同一点位置上黑点是圆形、相邻的点互相重叠：
 *       24 针机针距 1/180 英寸（8 针位图 1/60 英寸）、点径约 0.19 毫米，
 *       9 针机针距 1/72 英寸、点径约 0.30 毫米，所以两种机器打出来的粗细与点的形状不同；
 *       位图结束后打印头停在最后一列的右边，不自动回左端，要用 CR 或 LF 回去；
 *       输出时机：收到 FF；写满一张纸；复位（断电或硬复位）与控制方要求退纸时输出纸上的全部内容；
 *       一段时间（几秒，主时钟计）没有收到数据或控制线变化时纸停在撕纸位置：输出这一页但不结束它，
 *       之后再收到数据就接着画这一页，再次输出时标为同一页的再次输出（PrintedPage::continued）；
 *       页上没有任何点时不输出；复位线出现上升沿时只恢复默认设置、打印头回左端，不退纸；
 *       数据在 writeData 时就被打印机收下：
 *       6576 的芯片写 $4025 时自动产生选通，选通线的电平只用来重新计时；
 *       状态线：始终联机、不忙、不缺纸、不出错，应答为高；
 *       型号：每次访问都按输出方给出的用户选择（PrinterOutput::model）
 *       工作：“不接”时状态线与 NullParallelPort 相同、
 *       收到的字节与控制线变化都不理会；9 针机不认 24 针的 ESC * 密度（命令与数据都丢弃），
 *       行距以 1/216 英寸计、ESC A 以 1/72 英寸计；
 *       24 针机两种密度都认，行距以 1/180 英寸计、ESC A 以 1/60 英寸计，
 *       不认识的 ESC * 密度按 180 点/英寸的 24 针画；
 *       其他：没有任何对话框；长度为 0 的位图命令什么也不画。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "contracts/hardware/parallel-port.hpp"
#include "contracts/hardware/printer-output.hpp"
#include "contracts/hardware/scheduler.hpp"

namespace ember::logic::hardware {

/** 虚拟针式打印机。 */
class PrinterEscp final : public contracts::hardware::ParallelPort, public contracts::hardware::PrinterControl, public contracts::hardware::EventListener {
 public:
  /** 页面每英寸的像素数。 */
  static constexpr int DOTS_PER_INCH = 720;
  /** 窄行纸的宽度与可打印宽度（像素，8.5 英寸与 8 英寸）。 */
  static constexpr int NARROW_PAGE_WIDTH = 6120;
  static constexpr int NARROW_PRINTABLE_WIDTH = 5760;
  /** 宽行纸的宽度与可打印宽度（像素，14 英寸与 13.6 英寸）。 */
  static constexpr int WIDE_PAGE_WIDTH = 10080;
  static constexpr int WIDE_PRINTABLE_WIDTH = 9792;
  /** 默认页长（像素，11 英寸）与 ESC C 能设的最大页长（22 英寸）。 */
  static constexpr int DEFAULT_PAGE_LENGTH = 7920;
  static constexpr int MAX_PAGE_LENGTH = 15840;
  /** 左边距（像素，0.25 英寸）。 */
  static constexpr int LEFT_MARGIN = 180;
  /** 页首离撕纸孔的距离（像素，约 0.48 英寸）。 */
  static constexpr int TOP_MARGIN = 346;
  /** 默认行距（像素，1/6 英寸）。 */
  static constexpr int DEFAULT_LINE_SPACE = 120;
  /** 默认字符宽度（像素，10 字符/英寸）。 */
  static constexpr int DEFAULT_CELL_WIDTH = 72;

  /**
   * @param scheduler 调度器，没有数据的超时靠它的事件。
   * @param output 输出方，必须活到本对象销毁。
   * @param timeoutTicks 没有数据多久之后纸停到撕纸位置、输出当前页（主时钟周期数）。
   */
  PrinterEscp(contracts::hardware::Scheduler& scheduler, contracts::hardware::PrinterOutput& output, contracts::hardware::MasterTime timeoutTicks);

  ~PrinterEscp() override;

  PrinterEscp(const PrinterEscp&) = delete;
  PrinterEscp& operator=(const PrinterEscp&) = delete;

  /* ParallelPort */
  void writeData(std::uint8_t value) override;
  void setStrobeN(bool high) override;
  void setSelectPrinterN(bool high) override;
  void setLineFeedN(bool high) override;
  void setReset(bool high) override;
  [[nodiscard]] bool ack() const override { return true; }
  [[nodiscard]] bool paperOut() const override { return !attached(); }
  [[nodiscard]] bool select() const override { return true; }
  [[nodiscard]] bool error() const override { return false; }
  [[nodiscard]] bool busyN() const override { return attached(); }
  void reset() override;
  [[nodiscard]] bool attached() const override { return output_.model() != contracts::hardware::PrinterModel::None; }

  /* PrinterControl */
  [[nodiscard]] bool pageHasContent() const override { return pageOpen_ && hasInk_; }
  [[nodiscard]] bool pageSaved() const override { return pageHasContent() && previewed_ && !dirty_; }
  [[nodiscard]] std::uint64_t pagesOutput() const override { return pagesOutput_; }
  /* 【Web 移植补丁】见 PrinterControl::headOffsetPixels。 */
  [[nodiscard]] int headOffsetPixels() const override { return pageOpen_ ? pen_.y : 0; }
  [[nodiscard]] std::uint32_t printActivity() const override {
    return (static_cast<std::uint32_t>(feedCount_) << 16) | dotCount_;
  }
  void flushPage() override;

  /* EventListener */
  void onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) override;

  /** 是否有一页正在画（收到过数据或 ESC @ 而没有输出）。 */
  [[nodiscard]] bool pageOpen() const { return pageOpen_; }
  /** 打开后回车同时下移一个行距（有的驱动程序不发换行，靠回车让纸前进），复位不改它。 */
  void setAutoLineFeed(bool on) { autoLineFeed_ = on; }

 private:
  /** 数据流的状态。 */
  enum class State : std::uint8_t { Idle, Esc, Param, Bitmap, Skip, TabList };

  /** 一页的画笔状态。 */
  struct Pen {
    /** 打印头的位置：离左边距、上边距的像素数。 */
    int x{0};
    int y{0};
    /** 行距（像素）。 */
    int lineSpace{DEFAULT_LINE_SPACE};
    /** 位图：相邻两列的间距（像素）、相邻两根针的间距（像素）、每列的针数（8 或 24）。 */
    int columnStep{12};
    int pinStep{10};
    int pins{8};
    /** 位图一列里已经读了几个字节。 */
    int byteInColumn{0};
    /** 字符宽度（像素，不含窄体字的缩放）与窄体字开关。 */
    int cellWidth{DEFAULT_CELL_WIDTH};
    bool condensed{false};
  };

  void process(std::uint8_t value);
  void processControl(std::uint8_t value);
  void processEsc(std::uint8_t command);
  void executeParams();
  void startBitmap(int dpiX, int pinStep, int pins, std::size_t columns);
  void drawBits(std::uint8_t data);
  void printCharacter(std::uint8_t character);
  [[nodiscard]] int characterWidth() const;
  /** 打印头离撕纸孔 sheetY 像素处的黑点；落在当前这张纸以下的画在下一张纸上。 */
  void dot(int centerX, int sheetY);
  [[nodiscard]] bool fillRun(std::vector<std::uint8_t>& sheet, int row, int first, int last) const;
  /** 开始一张纸：纸宽按用户的选择定，已经落在这张纸上的点（上一张跨过撕纸孔的部分）一起带上。 */
  void openPage();
  /** 输出当前这张纸（有还没输出的内容时）并结束它；落在下一张纸上的点留给下一张。 */
  void closePage();
  /** 结束当前这张纸，接着开始下一张，打印头位置不变。 */
  void nextSheet();
  /** 退纸：输出当前这张纸与落在下一张纸上的点，打印头回到新一张纸的页首左端。 */
  void ejectAll();
  /** 纸停在撕纸位置：输出当前页但不结束它。 */
  void showAtTearOff();
  /** 竖直位置前进 pixels 个像素；越过撕纸孔（或跳过撕纸孔的页底）时换下一张纸。 */
  void advance(int pixels);
  /** 改页长：当前这张纸跟着变长或变短。 */
  void setPageLength(int pixels);
  /** 把行距、字距、页长这类设置恢复成默认值（ESC @）。 */
  void resetModes();
  /** 可打印宽度（像素）。 */
  [[nodiscard]] int printableWidth() const { return sheetWidth_ == WIDE_PAGE_WIDTH ? WIDE_PRINTABLE_WIDTH : NARROW_PRINTABLE_WIDTH; }
  void restartTimeout();
  void cancelTimeout();
  /** 用户选的是 24 针机。 */
  [[nodiscard]] bool twentyFourPin() const { return output_.model() == contracts::hardware::PrinterModel::TwentyFourPin; }
  /** 行距、进纸的单位换算成像素：24 针机 1/180 英寸，9 针机 1/216 英寸。 */
  [[nodiscard]] int unitsToPixels(int units) const { return twentyFourPin() ? units * 4 : (units * 10 + 1) / 3; }

  contracts::hardware::Scheduler& scheduler_;
  contracts::hardware::PrinterOutput& output_;
  contracts::hardware::MasterTime timeoutTicks_;
  contracts::hardware::EventId timeoutEvent_{contracts::hardware::NO_EVENT};

  State state_{State::Idle};
  std::uint8_t escCommand_{0};
  /** 位图或要跳过的数据还剩几个字节。 */
  std::size_t dataLength_{0};
  /** 制表位列表的字节数（防止无结束符时一直读下去）。 */
  std::size_t tabListLength_{0};
  std::array<std::uint8_t, 3> params_{};
  std::size_t paramCount_{0};
  std::size_t paramLength_{0};
  Pen pen_;
  bool resetLine_{false};

  std::uint16_t dotCount_{0}, feedCount_{0};
  bool pageOpen_{false};
  bool autoLineFeed_{false};
  bool hasInk_{false};
  /** 上次输出（停在撕纸位置）之后又画了点。 */
  bool dirty_{false};
  /** 这张纸已经在撕纸位置输出过。 */
  bool previewed_{false};
  std::uint64_t pagesOutput_{0};
  /** 页长（像素）与跳过撕纸孔时页底留出的距离（像素，0 表示不跳过）。 */
  int pageLength_{DEFAULT_PAGE_LENGTH};
  int skipPerforation_{0};
  /** 当前这张纸的宽与高（像素）。 */
  int sheetWidth_{NARROW_PAGE_WIDTH};
  int sheetHeight_{DEFAULT_PAGE_LENGTH};
  /** 当前这张纸的位图：每行 sheetWidth_ / 8 字节，高位在左，1 表示黑点；没有页时为空。 */
  std::vector<std::uint8_t> bits_;
  /** 下一张纸上已经落下的点（打印头跨过撕纸孔时），大小与当前这张相同；没有时为空。 */
  std::vector<std::uint8_t> nextBits_;
  bool nextHasInk_{false};
};

}  /* namespace ember::logic::hardware */
