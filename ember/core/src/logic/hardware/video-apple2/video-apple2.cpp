/*
 * ------------------------------------------------------------------------
 * 名称：video-apple2.cpp
 * 说明：苹果 II 类视频生成器的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/video-apple2/video-apple2.hpp"

#include <algorithm>
#include <array>

#include "contracts/hardware/scheduler-state.hpp"
#include "logic/hardware/video-apple2/apple2-font.hpp"

namespace ember::logic::hardware {

namespace {

namespace hw = contracts::hardware;

/** 文本屏每行的字符数，字符的点宽与行高。 */
constexpr int TEXT_COLUMNS = 40;
constexpr int GLYPH_WIDTH = 7;
constexpr int GLYPH_HEIGHT = 8;
/** 苹果点的宽。 */
constexpr int DOT_COLUMNS = 280;
/** 混合模式下文本占的起始行。 */
constexpr int MIXED_FIRST_TEXT_ROW = 20;
/** 闪烁字符每隔多少帧翻转一次。 */
constexpr std::uint64_t FLASH_FRAMES = 16;

constexpr std::uint16_t TEXT_PAGE_1 = 0x0400;
constexpr std::uint16_t TEXT_PAGE_2 = 0x0800;
constexpr std::uint16_t HIRES_PAGE_1 = 0x2000;
constexpr std::uint16_t HIRES_PAGE_2 = 0x4000;

constexpr std::uint32_t rgb(std::uint32_t red, std::uint32_t green, std::uint32_t blue) { return 0xFF000000U | (blue << 16) | (green << 8) | red; }

constexpr std::uint32_t BLACK = rgb(0, 0, 0);
constexpr std::uint32_t WHITE = rgb(255, 255, 255);

/** 灰度：用亮度公式算出的灰色。 */
constexpr std::uint32_t grayOf(std::uint32_t color) {
  const std::uint32_t red = color & 0xFFU;
  const std::uint32_t green = (color >> 8) & 0xFFU;
  const std::uint32_t blue = (color >> 16) & 0xFFU;
  const std::uint32_t level = (red * 30 + green * 59 + blue * 11) / 100;
  return rgb(level, level, level);
}

/** 低分辨率的 16 种颜色。 */
constexpr std::array<std::uint32_t, 16> LORES_COLORS = {rgb(0, 0, 0),       rgb(227, 30, 96),  rgb(96, 78, 189),   rgb(255, 68, 253), rgb(0, 163, 96),    rgb(156, 156, 156), rgb(20, 207, 253), rgb(208, 195, 255),
                                                        rgb(96, 114, 3),    rgb(255, 106, 60), rgb(156, 156, 156), rgb(255, 160, 208), rgb(20, 245, 60), rgb(208, 221, 141), rgb(114, 255, 208), rgb(255, 255, 255)};

/** 高分辨率每个苹果点占两个半点（色彩副载波每周期四个半点），一行 560 个半点。 */
constexpr int HALF_DOTS_PER_LINE = DOT_COLUMNS * 2;
constexpr int HALF_DOTS_PER_BYTE = GLYPH_WIDTH * 2;
/** 单独的亮点按起点相位（对四取余）显示的颜色：紫、蓝、绿、橙。 */
constexpr std::array<std::uint32_t, 4> PHASE_COLORS = {LORES_COLORS[3], LORES_COLORS[6], LORES_COLORS[12], LORES_COLORS[9]};

/** 文本第 row 行（0 到 23）的起始地址偏移：每 8 行一组，组内每行间隔 $80，每组间隔 $28。 */
constexpr std::uint16_t textRowOffset(int row) { return static_cast<std::uint16_t>((row & 7) * 0x80 + (row >> 3) * 0x28); }

/** 高分辨率第 line 行（0 到 191）的起始地址偏移。 */
constexpr std::uint16_t hiresLineOffset(int line) { return static_cast<std::uint16_t>((line & 7) * 0x400 + ((line >> 3) & 7) * 0x80 + (line >> 6) * 0x28); }

}  // namespace

VideoApple2::VideoApple2(hw::Scheduler& scheduler, const Apple2VideoSource& source, hw::MasterTime lineTicks, hw::MasterTime stretchTicks)
    : scheduler_(scheduler),
      source_(source),
      lineTicks_(lineTicks),
      cycleTicks_((lineTicks - stretchTicks) / CYCLES_PER_LINE),
      lastCycleTicks_(cycleTicks_ + stretchTicks),
      pixels_(static_cast<std::size_t>(FRAME_WIDTH) * FRAME_HEIGHT, BLACK) {}

void VideoApple2::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("VA2V"));
  hw::saveEvent(out, scheduler_, event_);
  out.i64(frameStart_);
  out.i32(line_);
  out.i32(cycleInLine_);
  out.boolean(colorEnabled_);
  out.u64(frameCount_);
  out.u32(static_cast<std::uint32_t>(pixels_.size()));
  out.bytes({reinterpret_cast<const std::uint8_t*>(pixels_.data()), pixels_.size() * sizeof(std::uint32_t)});
  out.bytes(hiresSignal_);
  out.i32(hiresScanPos_);
  out.u32(hiresPrevColor_);
  out.i32(hiresPrevEnd_);
  out.u8(hiresPrevLast_);
}

void VideoApple2::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("VA2V"));
  event_ = hw::loadEvent(in, scheduler_, *this);
  frameStart_ = in.i64();
  line_ = in.i32();
  cycleInLine_ = in.i32();
  colorEnabled_ = in.boolean();
  frameCount_ = in.u64();
  pixels_.resize(in.count(1U << 24U));
  in.bytes({reinterpret_cast<std::uint8_t*>(pixels_.data()), pixels_.size() * sizeof(std::uint32_t)});
  in.bytes(hiresSignal_);
  hiresScanPos_ = in.i32();
  hiresPrevColor_ = in.u32();
  hiresPrevEnd_ = in.i32();
  hiresPrevLast_ = in.u8();
}

void VideoApple2::reset(bool power) {
  if (event_ != hw::NO_EVENT) scheduler_.cancel(event_);
  if (power) {
    std::fill(pixels_.begin(), pixels_.end(), BLACK);
    frameCount_ = 0;
  }
  frameStart_ = scheduler_.now();
  line_ = 0;
  cycleInLine_ = 0;
  event_ = scheduler_.scheduleAt(frameStart_ + cycleTicks_, *this, 0);
}

void VideoApple2::halt() {
  if (event_ != hw::NO_EVENT) scheduler_.cancel(event_);
  event_ = hw::NO_EVENT;
}

hw::FrameBuffer VideoApple2::frame() const {
  if (frameCount_ == 0) return hw::FrameBuffer{};
  return hw::FrameBuffer{FRAME_WIDTH, FRAME_HEIGHT, std::span<const std::uint32_t>(pixels_)};
}

int VideoApple2::scanline() const {
  const hw::MasterTime elapsed = std::max<hw::MasterTime>(0, scheduler_.now() - frameStart_);
  return std::min<int>(SCANLINES_PER_FRAME - 1, static_cast<int>(elapsed / lineTicks_));
}

std::vector<std::uint32_t> VideoApple2::loresColors() { return std::vector<std::uint32_t>(LORES_COLORS.begin(), LORES_COLORS.end()); }

void VideoApple2::onEvent(hw::MasterTime when, std::uint32_t /*tag*/) {
  // 刚过完一个 CPU 周期：可见周期按此刻的显示开关与主存画这个周期对应的一字节。
  if (line_ < DISPLAY_SCANLINES && cycleInLine_ >= HBL_CYCLES) renderCycle(line_, cycleInLine_);
  ++cycleInLine_;
  hw::MasterTime next = cycleTicks_;
  if (cycleInLine_ == CYCLES_PER_LINE) {
    cycleInLine_ = 0;
    ++line_;
    if (line_ == SCANLINES_PER_FRAME) {
      line_ = 0;
      ++frameCount_;
      frameStart_ = when;
    }
  } else if (cycleInLine_ == CYCLES_PER_LINE - 1) {
    // 下一个是行末被拉长的周期。
    next = lastCycleTicks_;
  }
  event_ = scheduler_.scheduleAt(when + next, *this, 0);
}

void VideoApple2::renderNow() {
  for (int line = 0; line < DISPLAY_SCANLINES; ++line) {
    beginLine(line);
    for (int column = 0; column < TEXT_COLUMNS; ++column) renderColumn(line, column, column == TEXT_COLUMNS - 1);
  }
}

std::uint16_t VideoApple2::floatingBusAddress() const {
  // 真机扫描器的计数器方程：水平计数器每行 65 拍，行内第 41 拍预置（跳过一个状态）；
  // 垂直计数器每帧 262 行，第 256 行预置。消隐期也用同一套方程，读出屏幕孔洞与幻影行。
  const int hClock = (cycleInLine_ + 40) % CYCLES_PER_LINE;
  int hState = 0x18 + hClock;
  if (hClock >= 41) --hState;
  const int h0 = hState & 1, h1 = (hState >> 1) & 1, h2 = (hState >> 2) & 1;
  const int h3 = (hState >> 3) & 1, h4 = (hState >> 4) & 1, h5 = (hState >> 5) & 1;
  int vState = 0x100 + line_;
  if (line_ >= 256) vState -= SCANLINES_PER_FRAME;
  const int vA = vState & 1, vB = (vState >> 1) & 1, vC = (vState >> 2) & 1;
  const int v0 = (vState >> 3) & 1, v1 = (vState >> 4) & 1, v2 = (vState >> 5) & 1;
  const int v3 = (vState >> 6) & 1, v4 = (vState >> 7) & 1;
  const Apple2VideoMode mode = source_.videoMode();
  bool hires = mode.hires && !mode.text;
  // 混合模式的底部文本区（含消隐期的幻影行）用文本地址。
  if (hires && mode.mixed && v4 != 0 && v2 != 0) hires = false;
  const int sum = (0x0D + ((h5 << 2) | (h4 << 1) | h3) + ((v4 << 3) | (v3 << 2) | (v4 << 1) | v3)) & 0x0F;
  auto address = static_cast<std::uint16_t>(h0 | (h1 << 1) | (h2 << 2) | (sum << 3));
  // 苹果 II 的文本/低分辨率在水平消隐期地址加 $1000（高分辨率不加）；苹果 IIe 不加。
  if (blankingAddressOffset_ && !hires && h5 == 0 && (h4 == 0 || h3 == 0)) address |= 1U << 12;
  address |= static_cast<std::uint16_t>((v0 << 7) | (v1 << 8) | (v2 << 9));
  if (hires) {
    address |= static_cast<std::uint16_t>((vA << 10) | (vB << 11) | (vC << 12));
    address |= static_cast<std::uint16_t>(1U << (mode.page2 ? 14 : 13));
  } else {
    address |= static_cast<std::uint16_t>(1U << (mode.page2 ? 11 : 10));
  }
  return address;
}

void VideoApple2::renderCycle(int line, int cycle) {
  const int column = cycle - HBL_CYCLES;
  if (column == 0) beginLine(line);
  renderColumn(line, column, cycle == CYCLES_PER_LINE - 1);
}

void VideoApple2::beginLine(int line) {
  const std::size_t row = static_cast<std::size_t>(line) * 2 * FRAME_WIDTH;
  std::fill(pixels_.begin() + static_cast<std::ptrdiff_t>(row), pixels_.begin() + static_cast<std::ptrdiff_t>(row + 2 * FRAME_WIDTH), BLACK);
  hiresScanPos_ = 0;
  hiresPrevColor_ = BLACK;
  hiresPrevEnd_ = 0;
  hiresPrevLast_ = 0;
}

void VideoApple2::renderColumn(int line, int column, bool last) {
  const Apple2VideoMode mode = source_.videoMode();
  colorEnabled_ = mode.colorEnabled;
  const std::uint16_t textPage = mode.page2 ? TEXT_PAGE_2 : TEXT_PAGE_1;
  const bool text = mode.text || (mode.mixed && line >= MIXED_FIRST_TEXT_ROW * GLYPH_HEIGHT);
  const bool doubleHires = !text && mode.hires && mode.column80 && mode.doubleHires;
  if (text) {
    if (mode.column80) renderText80Byte(line, column, textPage);
    else renderTextByte(line, column, textPage);
  } else if (doubleHires) {
    renderDoubleHiresByte(line, column, mode.page2 ? HIRES_PAGE_2 : HIRES_PAGE_1);
  } else if (mode.hires) {
    hiresAppend(column, source_.readVideoByte(static_cast<std::uint16_t>((mode.page2 ? HIRES_PAGE_2 : HIRES_PAGE_1) + hiresLineOffset(line) + column)));
  } else if (mode.column80 && (!mode.strictDoubleLores || mode.doubleHires)) {
    renderDoubleLoresByte(line, column, textPage);
  } else {
    renderLoresByte(line, column, textPage);
  }
  // 非高分辨率的字节也要推进信号（补 0），模式切回高分辨率时相位与延迟才接得上。
  if (text || doubleHires || !mode.hires) hiresAppend(column, 0);
  // 一行的最后一列要把最后一个字节也结算完（结算范围到行尾），否则它里面孤立的亮点画不出来。
  hiresFlush(line, last ? HALF_DOTS_PER_LINE : column * HALF_DOTS_PER_BYTE, last);
}

void VideoApple2::putDot(int x, int y, std::uint32_t color) {
  const std::size_t index = static_cast<std::size_t>(y) * 2 * FRAME_WIDTH + static_cast<std::size_t>(x) * 2;
  pixels_[index] = color;
  pixels_[index + 1] = color;
  pixels_[index + FRAME_WIDTH] = color;
  pixels_[index + FRAME_WIDTH + 1] = color;
}

void VideoApple2::putPixel(int x, int y, std::uint32_t color) {
  const std::size_t index = static_cast<std::size_t>(y) * 2 * FRAME_WIDTH + static_cast<std::size_t>(x);
  pixels_[index] = color;
  pixels_[index + FRAME_WIDTH] = color;
}

std::uint8_t VideoApple2::glyphBits(std::uint8_t value, int glyphLine, bool& inverted) const {
  const bool flashOff = ((frameCount_ / FLASH_FRAMES) & 1U) != 0;
  if (!fullCharset_.empty()) {
    // 反相已含在字模里；主字符集的闪烁字符（$40-$7F）在闪烁周期里整个取反。
    const bool alt = source_.videoMode().altCharset;
    inverted = false;
    const std::uint8_t bits = fullCharset_[((alt ? 256U : 0U) + value) * apple2::FONT_GLYPH_HEIGHT + static_cast<std::size_t>(glyphLine)];
    return !alt && (value & 0xC0U) == 0x40U && flashOff ? static_cast<std::uint8_t>(bits ^ 0x7FU) : bits;
  }
  inverted = value < 0x40 || (value < 0x80 && flashOff);
  if (!characterRom_.empty()) {
    // $80 以上（正常显示）取低 7 位；$80 以下（反相、闪烁）取低 6 位，和 $00-$3F 用同一批字模。
    const std::size_t index = value >= 0x80 ? (value & 0x7F) : (value & 0x3F);
    return characterRom_[index * apple2::FONT_GLYPH_HEIGHT + static_cast<std::size_t>(glyphLine)];
  }
  // 字符码：$E0 以上显示小写字母与符号，其余取低 6 位显示成 $20-$5F 的字符。
  std::uint8_t ascii = 0;
  if (value >= 0xE0) {
    ascii = value & 0x7F;
  } else {
    const std::uint8_t index = value & 0x3F;
    ascii = index < 0x20 ? static_cast<std::uint8_t>(index + 0x40) : index;
  }
  const std::size_t glyph = static_cast<std::size_t>(std::clamp<int>(ascii, 0x20, 0x7F) - 0x20) * apple2::FONT_GLYPH_HEIGHT;
  return apple2::TEXT_FONT[glyph + static_cast<std::size_t>(glyphLine)];
}

void VideoApple2::renderTextByte(int line, int column, std::uint16_t pageBase) {
  const int row = line / GLYPH_HEIGHT;
  const int glyphLine = line % GLYPH_HEIGHT;
  const std::uint8_t value = source_.readVideoByte(static_cast<std::uint16_t>(pageBase + textRowOffset(row) + column));
  bool inverted = false;
  const std::uint8_t bits = glyphBits(value, glyphLine, inverted);
  for (int dot = 0; dot < GLYPH_WIDTH; ++dot) {
    const bool lit = (((bits >> dot) & 1U) != 0) != inverted;
    putDot(column * GLYPH_WIDTH + dot, line, lit ? WHITE : BLACK);
  }
}

void VideoApple2::renderText80Byte(int line, int column, std::uint16_t pageBase) {
  const int row = line / GLYPH_HEIGHT;
  const int glyphLine = line % GLYPH_HEIGHT;
  const auto address = static_cast<std::uint16_t>(pageBase + textRowOffset(row) + column);
  const std::uint8_t values[2] = {source_.readVideoAuxByte(address), source_.readVideoByte(address)};
  for (int half = 0; half < 2; ++half) {
    bool inverted = false;
    const std::uint8_t bits = glyphBits(values[half], glyphLine, inverted);
    for (int dot = 0; dot < GLYPH_WIDTH; ++dot) {
      const bool lit = (((bits >> dot) & 1U) != 0) != inverted;
      putPixel(column * 2 * GLYPH_WIDTH + half * GLYPH_WIDTH + dot, line, lit ? WHITE : BLACK);
    }
  }
}

void VideoApple2::renderLoresByte(int line, int column, std::uint16_t pageBase) {
  const int row = line / GLYPH_HEIGHT;
  const bool upperHalf = line % GLYPH_HEIGHT < 4;
  const std::uint8_t value = source_.readVideoByte(static_cast<std::uint16_t>(pageBase + textRowOffset(row) + column));
  const std::uint8_t index = upperHalf ? (value & 0x0F) : (value >> 4);
  const std::uint32_t color = colorEnabled_ ? LORES_COLORS[index] : grayOf(LORES_COLORS[index]);
  for (int dot = 0; dot < GLYPH_WIDTH; ++dot) putDot(column * GLYPH_WIDTH + dot, line, color);
}

void VideoApple2::renderDoubleLoresByte(int line, int column, std::uint16_t pageBase) {
  const int row = line / GLYPH_HEIGHT;
  const bool upperHalf = line % GLYPH_HEIGHT < 4;
  const auto address = static_cast<std::uint16_t>(pageBase + textRowOffset(row) + column);
  const std::uint8_t values[2] = {source_.readVideoAuxByte(address), source_.readVideoByte(address)};
  for (int half = 0; half < 2; ++half) {
    const std::uint8_t index = upperHalf ? (values[half] & 0x0F) : (values[half] >> 4);
    const std::uint32_t color = colorEnabled_ ? LORES_COLORS[index] : grayOf(LORES_COLORS[index]);
    for (int dot = 0; dot < GLYPH_WIDTH; ++dot) putPixel(column * 2 * GLYPH_WIDTH + half * GLYPH_WIDTH + dot, line, color);
  }
}

void VideoApple2::renderDoubleHiresByte(int line, int column, std::uint16_t pageBase) {
  // 一对列（偶数列与它后面的奇数列）的辅存、主存字节依次排成 28 位（位 0 在最左），到奇数列时一起画出。
  if ((column & 1) == 0) return;
  const auto address = static_cast<std::uint16_t>(pageBase + hiresLineOffset(line) + column - 1);
  const std::uint8_t bytes[4] = {source_.readVideoAuxByte(address), source_.readVideoByte(address), source_.readVideoAuxByte(static_cast<std::uint16_t>(address + 1)),
                                 source_.readVideoByte(static_cast<std::uint16_t>(address + 1))};
  std::uint32_t bits = 0;
  for (int index = 0; index < 4; ++index) bits |= static_cast<std::uint32_t>(bytes[index] & 0x7F) << (index * GLYPH_WIDTH);
  const int first = (column - 1) * 2 * GLYPH_WIDTH;
  for (int cell = 0; cell < 7; ++cell) {
    const std::uint32_t nibble = (bits >> (cell * 4)) & 0x0F;
    // 四位一个色块，位序循环左移一位后取低分辨率的 16 色；不允许彩色时每位一个点，只有黑白。
    const std::uint32_t color = LORES_COLORS[((nibble & 7U) << 1) | (nibble >> 3)];
    for (int dot = 0; dot < 4; ++dot) putPixel(first + cell * 4 + dot, line, colorEnabled_ ? color : (((nibble >> dot) & 1U) != 0 ? WHITE : BLACK));
  }
}

void VideoApple2::hiresAppend(int column, std::uint8_t value) {
  // 视频信号：每个点两个半点；位 7 为 1 的字节整体延后一个半点，
  // 第一个半点保持前一字节的最后一个半点。
  const std::size_t base = static_cast<std::size_t>(column) * HALF_DOTS_PER_BYTE;
  std::uint8_t last = 0;
  for (int dot = 0; dot < GLYPH_WIDTH; ++dot) {
    const std::uint8_t level = (value >> dot) & 1U;
    hiresSignal_[base + static_cast<std::size_t>(dot * 2)] = level;
    hiresSignal_[base + static_cast<std::size_t>(dot * 2 + 1)] = level;
    last = level;
  }
  if ((value & 0x80U) != 0) {
    for (int half = HALF_DOTS_PER_BYTE - 1; half >= 1; --half) hiresSignal_[base + static_cast<std::size_t>(half)] = hiresSignal_[base + static_cast<std::size_t>(half - 1)];
    hiresSignal_[base] = hiresPrevLast_;
  }
  hiresPrevLast_ = last;
}

void VideoApple2::hiresFlush(int line, int limit, bool final) {
  // 连续亮三个半点以上是白；两个半点以内的单独亮点按起点相位取色，
  // 两个同色的单独亮点之间只隔两个半点以内时，中间补成同色，色块边缘不加色边。
  // 只结算 limit 之前的信号；亮点段延伸到已知信号末尾时可能被下一字节延长，留到下次。
  const int known = final ? HALF_DOTS_PER_LINE : limit + HALF_DOTS_PER_BYTE;
  const std::size_t row = static_cast<std::size_t>(line) * 2 * FRAME_WIDTH;
  const auto paint = [&](int from, int to, std::uint32_t color) {
    for (int x = from; x < to; ++x) {
      pixels_[row + static_cast<std::size_t>(x)] = color;
      pixels_[row + FRAME_WIDTH + static_cast<std::size_t>(x)] = color;
    }
  };
  while (hiresScanPos_ < limit) {
    if (hiresSignal_[static_cast<std::size_t>(hiresScanPos_)] == 0) {
      ++hiresScanPos_;
      continue;
    }
    const int start = hiresScanPos_;
    int end = start;
    while (end < known && hiresSignal_[static_cast<std::size_t>(end)] != 0) ++end;
    if (end == known && !final) break;
    const std::uint32_t color = (!colorEnabled_ || end - start >= 3) ? WHITE : PHASE_COLORS[static_cast<std::size_t>(start & 3)];
    paint(start, end, color);
    if (color != WHITE && color == hiresPrevColor_ && start - hiresPrevEnd_ <= 2) paint(hiresPrevEnd_, start, color);
    hiresPrevColor_ = color;
    hiresPrevEnd_ = end;
    hiresScanPos_ = end;
  }
}

}  // namespace ember::logic::hardware
