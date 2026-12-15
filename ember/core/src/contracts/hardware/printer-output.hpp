/*
 * ------------------------------------------------------------------------
 * 名称：printer-output.hpp
 * 说明：硬件契约：打印机的输出与控制。虚拟针式打印机把画好的一页交给输出方（保存成图片），
 *       控制方可以查询当前页的状态、退纸（输出纸上的全部内容）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：一页是 1 位每像素的位图：每行按字节补齐，高位在左，
 *       1 表示黑点；输出方在模拟线程上被调用，不要长时间占用。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <vector>

namespace ember::contracts::hardware {

/** 打印机输出的一页。 */
struct PrintedPage {
  /** 宽度（像素）。 */
  unsigned width{0};
  /** 高度（像素）。 */
  unsigned height{0};
  /** 位图：每行 (width + 7) / 8 字节，高位在左，1 表示黑点。 */
  std::vector<std::uint8_t> rows;
  /** 同一张纸的再次输出（停在撕纸位置后又打了内容）：替换上一次输出的这一页，不算新的一页。 */
  bool continued{false};
};

/** 用户选的打印机：不接、9 针、24 针。 */
enum class PrinterModel : std::uint8_t { None, NinePin, TwentyFourPin };

/** 用户选的纸：窄行（80 列）、宽行（136 列，只有 24 针机认）。 */
enum class PrinterPaper : std::uint8_t { Narrow, Wide };

/** 输出方：收到打印机输出的一页，并给出用户选的打印机。 */
class PrinterOutput {
 public:
  virtual ~PrinterOutput() = default;

  /** 收到一页（页上至少有一个点）。 */
  virtual void outputPage(PrintedPage page) = 0;

  /** 用户选的打印机；选“不接”时主机的并口上没有打印机。可在任意线程调用。 */
  [[nodiscard]] virtual PrinterModel model() const = 0;

  /** 用户选的纸；打印机在开始一张新纸时读取。可在任意线程调用。 */
  [[nodiscard]] virtual PrinterPaper paper() const = 0;
};

/** 打印机的控制：界面与调试服务经它查询和操作当前页。 */
class PrinterControl {
 public:
  virtual ~PrinterControl() = default;

  /** 当前页上是否已经有点。 */
  [[nodiscard]] virtual bool pageHasContent() const = 0;

  /** 当前页有内容，而且都已输出过（纸停在撕纸位置，之后没有新内容）。 */
  [[nodiscard]] virtual bool pageSaved() const = 0;

  /** 自这台打印机创建以来输出过的页数。 */
  [[nodiscard]] virtual std::uint64_t pagesOutput() const = 0;

  /**
   * 【Web 移植补丁】打印头已经在当前这张纸上走了多远（像素，从页首算起）。
   * 网页用它画"走纸"动效：纸往前走的距离必须等于已经打过的行数，
   * 不是按时间随便滚动。没有打开纸时为 0。
   */
  [[nodiscard]] virtual int headOffsetPixels() const { return 0; }
  /** Diagnostic counters for audible pin and paper activity, outside saved state. */
  [[nodiscard]] virtual std::uint32_t printActivity() const { return 0; }

  /**
   * 退纸：输出纸上的全部内容（含越过撕纸孔、落在下一张上的部分），
   * 之后从新的一张纸的页首打印；没有内容时没有效果。
   */
  virtual void flushPage() = 0;
};

}  /* namespace ember::contracts::hardware */
