/*
 * ------------------------------------------------------------------------
 * 名称：video-apple2.hpp
 * 说明：苹果 II 类视频生成器：40 列文本、低分辨率图形（40×48）、高分辨率图形（280×192）、
 *       混合模式（下面 4 行文本）与第 2 页；带辅存的机型还有 80 列文本、双低分辨率（80×48）与
 *       双高分辨率（560×192），每条扫描线结束时画出这一行，组成 560×384 的帧缓冲。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：画面按 CPU 周期结算：每过一个周期的时间（调度器事件）按此刻的显示开关与主存画出这个周期
 *       对应的一个字节（每行前 25 个周期是水平消隐，后 40 个周期各显示一字节），
 *       所以帧中间甚至同一行内切换文本、图形、第 2 页与混合模式的效果都能显示；
 *       每行末尾的拉长周期由 stretchTicks 参数给出（苹果类机型为 2，其余为 0）；
 *       文本：每个字符 7×8 个点（见 apple2-font.hpp），字节的高两位决定显示方式：$00-$3F 反相、
 *       $40-$7F 闪烁（约每 16 帧翻转一次）、$80-$FF 正常，
 *       $E0-$FF 显示小写字母与符号，其余显示大写字母与符号；机型接了字符发生器 ROM 时改按它取字模
 *       （setCharacterRom，$80 以上的字节取低 7 位选字模，$80 以下的取低 6 位，高两位只决定反相与闪烁）；
 *       接了完整的字符发生器时（setCharacterGenerator，苹果 IIe）按字符码和备用字符集开关直接取字模：
 *       主字符集的 $40-$7F 闪烁（字模是反相的，闪烁周期里整个取反），其余的反相已含在字模里；
 *       高分辨率：每字节 7 个点（低位在左），每个点占两个半点，位 7 为 1 的字节整体延后半个点；
 *       颜色按理想方式取：连续亮三个半点以上显示为白，单独的点按起点相位显示为紫、蓝、绿、橙，
 *       两个同色的单独点之间补成同色，得到实心色块，不模拟电视机造成的色边；
 *       不允许彩色时低分辨率显示成灰度、高分辨率只有黑白；
 *       80 列文本：每个周期画两个字符，辅存的字符在左、主存的在右，每个字符 7 个点、每点 1 个像素；
 *       双低分辨率：每个周期画两个色块，辅存的在左、主存的在右；
 *       双高分辨率：每两个周期（辅存与主存各 4 字节，共 28 位）画 28 个点，每 4 位一个色块，
 *       按位序旋转一位取低分辨率的 16 色；不允许彩色时每位一个点，只有黑白（560×192 单色）；
 *       帧缓冲的每个苹果点占 2×2 个像素，每像素 4 字节（R、G、B、A）；模块不读总线，
 *       主存、辅存与显示开关经 Apple2VideoSource 取得。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "contracts/hardware/ppu.hpp"
#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::logic::hardware {

/** 显示开关。 */
struct Apple2VideoMode {
  /** 文本模式（为假时是图形）。 */
  bool text{true};
  /** 混合模式：图形下面 4 行显示文本。 */
  bool mixed{false};
  /** 显示第 2 页。 */
  bool page2{false};
  /** 高分辨率（为假时是低分辨率）。 */
  bool hires{false};
  /** 允许彩色；为假时图形按亮度显示成灰度（高分辨率只有黑与白），文本不受影响。 */
  bool colorEnabled{true};
  /** 80 列显示：文本按 80 列，低分辨率按双低分辨率；只有带辅存的机型会给出真。 */
  bool column80{false};
  /** 双倍高分辨率：高分辨率下与 80 列显示同时为真时按 560×192 的双高分辨率显示。 */
  bool doubleHires{false};
  /** 备用字符集：只对接了完整字符发生器（setCharacterGenerator）的机型有用。 */
  bool altCharset{false};
  /** 为真时低分辨率图形要 80 列显示与双倍分辨率开关同时为真才按双低分辨率显示（苹果 IIe），否则只看 80 列显示。 */
  bool strictDoubleLores{false};
};

/** 视频生成器读取显示开关与主存的来源。 */
class Apple2VideoSource {
 public:
  virtual ~Apple2VideoSource() = default;

  /** 当前的显示开关。 */
  [[nodiscard]] virtual Apple2VideoMode videoMode() const = 0;

  /** 视频电路读主存的一个字节（只读主存，不经 ROM 与 I/O，没有副作用）。 */
  [[nodiscard]] virtual std::uint8_t readVideoByte(std::uint16_t address) const = 0;

  /** 视频电路读辅存的一个字节（同样没有副作用）；没有辅存的机型读到 0。 */
  [[nodiscard]] virtual std::uint8_t readVideoAuxByte(std::uint16_t /*address*/) const { return 0; }
};

/** 苹果 II 类视频生成器。 */
class VideoApple2 final : public contracts::hardware::EventListener {
 public:
  /** 帧缓冲的宽与高（像素）。 */
  static constexpr std::uint32_t FRAME_WIDTH = 560;
  static constexpr std::uint32_t FRAME_HEIGHT = 384;
  /** 每帧的扫描线数。 */
  static constexpr int SCANLINES_PER_FRAME = 262;
  /** 每帧显示画面的扫描线数，其后是垂直消隐。 */
  static constexpr int DISPLAY_SCANLINES = 192;

  /**
   * @param scheduler 调度器：每个 CPU 周期结束时的事件登记在它上面。
   * @param source 主存与显示开关的来源，必须活到本对象销毁。
   * @param lineTicks 一条扫描线占的主时钟周期数。
   * @param stretchTicks 每行最后一个周期比其他周期多占的主时钟周期数（拉长周期）。
   */
  VideoApple2(contracts::hardware::Scheduler& scheduler, const Apple2VideoSource& source, contracts::hardware::MasterTime lineTicks, contracts::hardware::MasterTime stretchTicks = 0);

  VideoApple2(const VideoApple2&) = delete;
  VideoApple2& operator=(const VideoApple2&) = delete;

  /** 上电或复位：丢弃旧事件，从现在起重新计帧；上电时清掉已画出的画面。 */
  void reset(bool power);

  /** 停止出帧（断电时）。 */
  void halt();

  /**
   * 接上字符发生器 ROM：128 个字模，每个 8 行，每行的低 7 位是点阵（位 0 在最左，1 为亮点），
   * 下标是字模号 × 8 + 行，字模号：显示字节在 $80 以上取低 7 位，在 $80 以下取低 6 位；
   * 显示字节小于 $40 时反相，$40 到 $7F 时闪烁。
   * 没有接时用自带的字库。数据必须活到本对象销毁。
   */
  void setCharacterRom(std::span<const std::uint8_t> glyphs) { characterRom_ = glyphs; }

  /**
   * 接上完整的字符发生器：2 套字符集（0 是主字符集，1 是备用字符集）× 256 个字符码 × 8 行，
   * 每行的低 7 位是点阵（位 0 在最左，1 为亮点），下标是（集号 × 256 + 字符码）× 8 + 行，
   * 反相已含在字模里；主字符集的 $40-$7F 是闪烁字符，字模是反相的，闪烁周期里整个取反。
   * 接上后不再用 setCharacterRom 与自带字库。数据必须活到本对象销毁。
   */
  void setCharacterGenerator(std::span<const std::uint8_t> glyphs) { fullCharset_ = glyphs; }

  /**
   * 扩描器在水平消隐期是否给文本与低分辨率的地址加 $1000（苹果 II/II+ 这样，默认为是；
   * 苹果 IIe 不加，浮空总线在消隐期读到的字节因此不同）。
   */
  void setBlankingAddressOffset(bool enabled) { blankingAddressOffset_ = enabled; }

  /** 最近一次完成的画面；还没有完成过时宽高为 0。 */
  [[nodiscard]] contracts::hardware::FrameBuffer frame() const;

  /** 已完成的帧数。 */
  [[nodiscard]] std::uint64_t frameCount() const { return frameCount_; }

  /** 当前的扫描线（0 到 261），调试用。 */
  [[nodiscard]] int scanline() const;

  /** 当前是否在垂直消隐期间（扫描线 192 到 261）。 */
  [[nodiscard]] bool inVerticalBlank() const { return scanline() >= DISPLAY_SCANLINES; }

  /** 低分辨率图形的 16 种颜色，每项内存顺序 R、G、B、A。 */
  [[nodiscard]] static std::vector<std::uint32_t> loresColors();

  /** 按当前的显示开关与主存立即画一帧到帧缓冲（不计帧），测试与调试用。 */
  void renderNow();

  /**
   * 扫描器此刻正在取的字节在主存里的地址（浮空总线）：按真机的扫描器方程由当前行与周期算出，
   * 含水平与垂直消隐期（消隐期读屏幕孔洞与幻影行）；混合模式底部 4 行用文本地址。
   */
  [[nodiscard]] std::uint16_t floatingBusAddress() const;

  /** 扫描器此刻正在取的字节（读不到驱动源的 I/O 地址时数据总线上就是它）。 */
  [[nodiscard]] std::uint8_t floatingBusByte() const { return source_.readVideoByte(floatingBusAddress()); }

  // EventListener
  void onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) override;

  /** 存档：扫描位置、帧计数、等待中的事件、已经画出的像素与高分辨率逐行状态。 */
  void saveState(contracts::hardware::StateWriter& out) const;

  /** 读档：调度器的时钟已经恢复、残留事件已清空之后调用。 */
  void loadState(contracts::hardware::StateReader& in);

 private:
  /** 每行的 CPU 周期数（最后一个被拉长）。 */
  static constexpr int CYCLES_PER_LINE = 65;
  /** 每行开头水平消隐的周期数，其后 40 个周期各显示一个字节。 */
  static constexpr int HBL_CYCLES = 25;

  /** 一个可见周期结束：按此刻的显示开关与主存画对应的一字节。 */
  void renderCycle(int line, int cycle);
  /** 画第 line 行第 column 字节（0 到 39）；last 为真时连高分辨率行尾的亮点一起结算。 */
  void renderColumn(int line, int column, bool last);
  void renderTextByte(int line, int column, std::uint16_t pageBase);
  /** 80 列文本：画第 column 个周期的两个字符（辅存在左、主存在右）。 */
  void renderText80Byte(int line, int column, std::uint16_t pageBase);
  /** 字符码 value 的第 glyphLine 行点阵（位 0 在最左）；inverted 带回这个字符是否反相显示。 */
  [[nodiscard]] std::uint8_t glyphBits(std::uint8_t value, int glyphLine, bool& inverted) const;
  void renderLoresByte(int line, int column, std::uint16_t pageBase);
  /** 双低分辨率：画第 column 个周期的两个色块（辅存在左、主存在右）。 */
  void renderDoubleLoresByte(int line, int column, std::uint16_t pageBase);
  /** 双高分辨率：奇数列时把这一对列的 28 个点画出来，偶数列不画。 */
  void renderDoubleHiresByte(int line, int column, std::uint16_t pageBase);
  /** 在帧缓冲里画一个 1×2 像素的点（80 列与双倍分辨率用）。 */
  void putPixel(int x, int y, std::uint32_t color);
  /** 高分辨率：追加一字节的半点信号（位 7 延迟一个半点）；非高分辨率的字节追加 0 保持连续。 */
  void hiresAppend(int column, std::uint8_t value);
  /** 把信号里已确定的亮点段上色写进帧缓冲；可能被后续字节延长的段留到下次。 */
  void hiresFlush(int line, int limit, bool final);
  /** 清掉第 line 行的帧缓冲像素并复位高分辨率的逐行状态。 */
  void beginLine(int line);
  /** 在帧缓冲里画一个苹果点（2×2 像素）。 */
  void putDot(int x, int y, std::uint32_t color);

  contracts::hardware::Scheduler& scheduler_;
  const Apple2VideoSource& source_;
  contracts::hardware::MasterTime lineTicks_;
  /** 普通周期与行末拉长周期各占的主时钟周期数。 */
  contracts::hardware::MasterTime cycleTicks_;
  contracts::hardware::MasterTime lastCycleTicks_;
  contracts::hardware::EventId event_{contracts::hardware::NO_EVENT};
  contracts::hardware::MasterTime frameStart_{0};
  /** 正在过的扫描线（0 到 261）与行内已过的周期数（0 到 64）。 */
  int line_{0};
  int cycleInLine_{0};
  /** 当前是否允许彩色（每个周期从显示开关读来）。 */
  bool colorEnabled_{true};
  /** 接上的字符发生器 ROM；为空时用自带字库。 */
  std::span<const std::uint8_t> characterRom_;
  /** 接上的完整字符发生器；为空时不用。 */
  std::span<const std::uint8_t> fullCharset_;
  /** 水平消隐期文本地址是否加 $1000。 */
  bool blankingAddressOffset_{true};
  std::uint64_t frameCount_{0};
  std::vector<std::uint32_t> pixels_;
  /** 高分辨率当前行的半点信号与增量上色状态。 */
  std::array<std::uint8_t, 560> hiresSignal_{};
  int hiresScanPos_{0};
  std::uint32_t hiresPrevColor_{0};
  int hiresPrevEnd_{0};
  std::uint8_t hiresPrevLast_{0};
};

}  // namespace ember::logic::hardware
