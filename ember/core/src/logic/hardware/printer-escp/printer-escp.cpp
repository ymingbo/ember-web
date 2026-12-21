/*
 * ------------------------------------------------------------------------
 * 名称：printer-escp.cpp
 * 说明：虚拟针式打印机模块的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：页面以 720 点/英寸的像素为单位，黑点按针的真实间距与点径画成圆形。
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/printer-escp/printer-escp.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "shared/fonts/font8x8.hpp"

namespace ember::logic::hardware {

namespace hw = contracts::hardware;
namespace fonts = shared::fonts;

namespace {

constexpr std::uint8_t CHAR_BS = 0x08;
constexpr std::uint8_t CHAR_HT = 0x09;
constexpr std::uint8_t CHAR_LF = 0x0A;
constexpr std::uint8_t CHAR_FF = 0x0C;
constexpr std::uint8_t CHAR_CR = 0x0D;
constexpr std::uint8_t CHAR_SI = 0x0F;
constexpr std::uint8_t CHAR_DC2 = 0x12;
constexpr std::uint8_t CHAR_ESC = 0x1B;

constexpr std::uint8_t ESC_HEAD_LEFT = 0x3C;     /* < */
constexpr std::uint8_t ESC_RESET = 0x40;         /* @ */
constexpr std::uint8_t ESC_LINE_SPACING = 0x33;  /* 3 */
constexpr std::uint8_t ESC_LINE_SPACING_72 = 0x41; /* A */
constexpr std::uint8_t ESC_LINE_SPACING_8 = 0x30;  /* 0 */
constexpr std::uint8_t ESC_LINE_SPACING_7_72 = 0x31; /* 1 */
constexpr std::uint8_t ESC_LINE_SPACING_6 = 0x32;  /* 2 */
constexpr std::uint8_t ESC_GRAPHICS_60 = 0x4B;   /* K */
constexpr std::uint8_t ESC_GRAPHICS_120 = 0x4C;  /* L */
constexpr std::uint8_t ESC_GRAPHICS_120_FAST = 0x59; /* Y */
constexpr std::uint8_t ESC_GRAPHICS_240 = 0x5A;  /* Z */
constexpr std::uint8_t ESC_ABSOLUTE_POSITION = 0x24; /* $ */
constexpr std::uint8_t ESC_RELATIVE_POSITION = 0x5C; /* 反斜杠 */
constexpr std::uint8_t ESC_ADVANCE = 0x4A;       /* J */
constexpr std::uint8_t ESC_BOTTOM_MARGIN = 0x4E; /* N */
constexpr std::uint8_t ESC_CANCEL_BOTTOM_MARGIN = 0x4F; /* O */
constexpr std::uint8_t ESC_PAGE_LENGTH = 0x43;   /* C */
constexpr std::uint8_t ESC_GRAPHICS = 0x2A;      /* * */
constexpr std::uint8_t ESC_EXTENDED = 0x28;      /* ( */
constexpr std::uint8_t ESC_GRAPHICS_9 = 0x5E;    /* ^ */
constexpr std::uint8_t ESC_PITCH_10 = 0x50;      /* P */
constexpr std::uint8_t ESC_PITCH_12 = 0x4D;      /* M */
constexpr std::uint8_t ESC_PITCH_15 = 0x67;      /* g */
constexpr std::uint8_t ESC_VERTICAL_TABS = 0x42; /* B */
constexpr std::uint8_t ESC_HORIZONTAL_TABS = 0x44; /* D */
constexpr std::uint8_t ESC_VERTICAL_TAB_CHANNEL = 0x62; /* b */

/** 行距：1/8 英寸、7/72 英寸、1/6 英寸（像素）。 */
constexpr int LINE_SPACE_8 = 90;
constexpr int LINE_SPACE_7_72 = 70;
constexpr int LINE_SPACE_6 = 120;

/** 三种字距（10、12、15 字符/英寸）的字符宽度（像素）。 */
constexpr int CELL_WIDTH_12 = 60;
constexpr int CELL_WIDTH_15 = 48;

/** 窄体字的宽度是正常字符的 7/12。 */
constexpr int CONDENSED_NUMERATOR = 7;
constexpr int CONDENSED_DENOMINATOR = 12;

/** 制表位：每 8 个字符一格。 */
constexpr int TAB_CHARACTERS = 8;
/** 制表位列表最多读这么多字节。 */
constexpr std::size_t TAB_LIST_LIMIT = 32;

/** 位图的针距（像素）：9 针机 1/72 英寸，24 针机的 8 针位图 1/60 英寸、24 针位图 1/180 英寸。 */
constexpr int PIN_STEP_9 = 10;
constexpr int PIN_STEP_24_EIGHT = 12;
constexpr int PIN_STEP_24 = 4;

/** 24 针机打字时每个字模行占几根针的 2 倍（2.5 根）。 */
constexpr int TEXT_PINS_NUMERATOR = 5;
constexpr int TEXT_PINS_DENOMINATOR = 2;
/** 字模的列数与字符宽度里每个字形列占的比例。 */
constexpr int GLYPH_COLUMNS = 7;
constexpr int COLUMN_WIDTH_DIVISOR = 10;
/** 9 针机打字时字模行之间的针距，与位图的针距相同。 */
constexpr int TEXT_PIN_STEP_9 = PIN_STEP_9;
/** 24 针机打字时同一字形列里相邻两个点的间距（像素，1/360 英寸）。 */
constexpr int TEXT_DOT_STEP_24 = 2;

/** 一个圆形黑点的形状：half[|dy|] 是离中心 |dy| 行处向左右各占的像素数，-1 表示没有。 */
struct DotShape {
  int radius;
  std::array<int, 5> half;
};

/** 按半径的平方（百分之一像素²）算出黑点的形状。 */
constexpr DotShape makeShape(int radiusSquaredHundredths) {
  DotShape shape{-1, {-1, -1, -1, -1, -1}};
  for (int dy = 0; dy < 5; ++dy) {
    for (int dx = 0; dx < 5; ++dx) {
      if ((dx * dx + dy * dy) * 100 <= radiusSquaredHundredths) shape.half[static_cast<std::size_t>(dy)] = dx;
    }
    if (shape.half[static_cast<std::size_t>(dy)] >= 0) shape.radius = dy;
  }
  return shape;
}

/** 24 针机的点径约 0.19 毫米（半径 2.7 像素），9 针机约 0.30 毫米（半径 4.2 像素）。 */
constexpr DotShape SHAPE_24 = makeShape(729);
constexpr DotShape SHAPE_9 = makeShape(1764);

/** ESC * 的点密度：mode 是 ESC * 的第一个参数，wide 为真是 24 针位图（一列 3 个字节）。 */
struct DotDensity {
  int mode;
  int dpiX;
  bool wide;
};

constexpr DotDensity DOT_DENSITIES[] = {
    {0, 60, false}, {1, 120, false}, {2, 120, false}, {3, 240, false},  {4, 80, false},
    {5, 72, false}, {6, 90, false},  {7, 144, false}, {32, 60, true},   {33, 120, true},
    {38, 90, true}, {39, 180, true}, {40, 360, true},
};

/** 不处理的 ESC 命令各带几个参数字节，读完后忽略；没列出的命令不带参数。 */
struct ParamCount {
  std::uint8_t command;
  std::uint8_t count;
};

constexpr ParamCount IGNORED_COMMANDS[] = {
    {0x20, 1}, {'!', 1}, {'%', 1}, {'-', 1}, {'/', 1}, {'5', 1}, {':', 3}, {'?', 2},
    {'I', 1},  {'Q', 1}, {'R', 1}, {'S', 1}, {'U', 1}, {'W', 1}, {'X', 3}, {'a', 1}, {'c', 2},
    {'e', 2},  {'f', 2}, {'i', 1}, {'j', 1}, {'k', 1}, {'l', 1}, {'p', 1}, {'q', 1}, {'r', 1},
    {'s', 1},  {'t', 1}, {'w', 1}, {'x', 1},
};

/** 一行位图的字节数。 */
std::size_t rowBytesOf(int width) { return static_cast<std::size_t>(width) / 8; }

/** 把一张纸的位图按左上对齐复制到另一种大小的纸上，放不下的部分丢弃。 */
void copySheet(const std::vector<std::uint8_t>& from, int fromWidth, int fromHeight, std::vector<std::uint8_t>& to, int toWidth, int toHeight) {
  const std::size_t fromRow = rowBytesOf(fromWidth);
  const std::size_t toRow = rowBytesOf(toWidth);
  const std::size_t bytes = std::min(fromRow, toRow);
  const int rows = std::min(fromHeight, toHeight);
  for (int row = 0; row < rows; ++row) {
    std::copy_n(from.begin() + static_cast<std::ptrdiff_t>(row * fromRow), bytes, to.begin() + static_cast<std::ptrdiff_t>(row * toRow));
  }
}

std::size_t ignoredParamCount(std::uint8_t command) {
  for (const ParamCount& entry : IGNORED_COMMANDS) {
    if (entry.command == command) return entry.count;
  }
  return 0;
}

}  /* namespace */

PrinterEscp::PrinterEscp(hw::Scheduler& scheduler, hw::PrinterOutput& output, hw::MasterTime timeoutTicks) : scheduler_(scheduler), output_(output), timeoutTicks_(timeoutTicks) {}

PrinterEscp::~PrinterEscp() { cancelTimeout(); }

/* ---------------------------------------------------------------- 并口 */

void PrinterEscp::writeData(std::uint8_t value) {
  if (!attached()) return;
  /* 每个送入打印机的数据字节推进活动计数。界面机械音效按此计数
     采样，不能使用 pagesOutput，那只在整页输出时才变化。 */
  ++activity_;
  /* 真实的针式打印机不需要 ESC @ 也能打印：收到数据时没有页就开一页。 */
  if (!pageOpen_) openPage();
  process(value);
  restartTimeout();
}

void PrinterEscp::setStrobeN(bool /*high*/) {
  if (attached()) restartTimeout();
}

void PrinterEscp::setSelectPrinterN(bool /*high*/) {
  if (attached()) restartTimeout();
}

void PrinterEscp::setLineFeedN(bool /*high*/) {
  if (attached()) restartTimeout();
}

void PrinterEscp::setReset(bool high) {
  if (!attached() || high == resetLine_) return;
  resetLine_ = high;
  restartTimeout();
  if (!high) return;
  /* 复位线出现上升沿：回到空闲、恢复默认设置、打印头回左端，纸不动。 */
  state_ = State::Idle;
  dataLength_ = 0;
  resetModes();
  pen_.x = 0;
}

void PrinterEscp::reset() {
  cancelTimeout();
  ejectAll();
  state_ = State::Idle;
  dataLength_ = 0;
  resetLine_ = false;
  resetModes();
}

void PrinterEscp::flushPage() { ejectAll(); }

/** 拔下打印机时纸上已有的内容先输出，之后并口上没有打印机；重新接上时从空闲开始。 */
void PrinterEscp::setConnected(bool connected) {
  if (connected == connected_) return;
  if (!connected) {
    cancelTimeout();
    ejectAll();
  }
  connected_ = connected;
  state_ = State::Idle;
  dataLength_ = 0;
  resetLine_ = false;
}

void PrinterEscp::onEvent(hw::MasterTime /*when*/, std::uint32_t /*tag*/) {
  timeoutEvent_ = hw::NO_EVENT;
  showAtTearOff();
}

void PrinterEscp::restartTimeout() {
  cancelTimeout();
  if (pageOpen_) timeoutEvent_ = scheduler_.scheduleAt(scheduler_.now() + timeoutTicks_, *this, 0);
}

void PrinterEscp::cancelTimeout() {
  if (timeoutEvent_ != hw::NO_EVENT) scheduler_.cancel(timeoutEvent_);
  timeoutEvent_ = hw::NO_EVENT;
}

/* ---------------------------------------------------------------- 数据流 */

void PrinterEscp::process(std::uint8_t value) {
  switch (state_) {
    case State::Bitmap:
      drawBits(value);
      if (--dataLength_ == 0) state_ = State::Idle;
      break;

    case State::Skip:
      if (--dataLength_ == 0) state_ = State::Idle;
      break;

    case State::TabList:
      /* 制表位列表以 0 结束。 */
      if (value == 0 || ++tabListLength_ >= TAB_LIST_LIMIT) state_ = State::Idle;
      break;

    case State::Idle:
      processControl(value);
      break;

    case State::Esc:
      processEsc(value);
      break;

    case State::Param:
      params_[paramCount_++] = value;
      if (paramCount_ >= paramLength_) executeParams();
      break;
  }
}

void PrinterEscp::processControl(std::uint8_t value) {
  switch (value) {
    case CHAR_LF:
      advance(pen_.lineSpace);
      /* 换行后打印头回到左端。 */
      pen_.x = 0;
      break;
    case CHAR_FF:
      /* 走到下一张纸的页首。 */
      nextSheet();
      pen_.x = 0;
      pen_.y = 0;
      break;
    case CHAR_CR:
      if (autoLineFeed_) advance(pen_.lineSpace);
      pen_.x = 0;
      break;
    case CHAR_ESC:
      state_ = State::Esc;
      break;
    case CHAR_BS:
      pen_.x = std::max(0, pen_.x - characterWidth());
      break;
    case CHAR_HT: {
      const int stop = characterWidth() * TAB_CHARACTERS;
      pen_.x = (pen_.x / stop + 1) * stop;
      break;
    }
    case CHAR_SI:
      pen_.condensed = true;
      break;
    case CHAR_DC2:
      pen_.condensed = false;
      break;
    default:
      if (value >= fonts::FONT8X8_FIRST && value <= fonts::FONT8X8_LAST) printCharacter(value);
      break;
  }
}

void PrinterEscp::processEsc(std::uint8_t command) {
  escCommand_ = command;
  paramCount_ = 0;
  state_ = State::Idle;
  switch (command) {
    case ESC_HEAD_LEFT:
      pen_.x = 0;
      break;
    case ESC_RESET:
      if (!pageOpen_) openPage();
      pen_.x = 0;
      resetModes();
      break;
    case ESC_LINE_SPACING_8:
      pen_.lineSpace = LINE_SPACE_8;
      break;
    case ESC_LINE_SPACING_7_72:
      pen_.lineSpace = LINE_SPACE_7_72;
      break;
    case ESC_LINE_SPACING_6:
      pen_.lineSpace = LINE_SPACE_6;
      break;
    case ESC_PITCH_10:
      pen_.cellWidth = PrinterEscp::DEFAULT_CELL_WIDTH;
      break;
    case ESC_PITCH_12:
      pen_.cellWidth = CELL_WIDTH_12;
      break;
    case ESC_PITCH_15:
      pen_.cellWidth = CELL_WIDTH_15;
      break;
    case ESC_CANCEL_BOTTOM_MARGIN:
      skipPerforation_ = 0;
      break;
    case ESC_VERTICAL_TABS:
    case ESC_HORIZONTAL_TABS:
      tabListLength_ = 0;
      state_ = State::TabList;
      break;
    case ESC_LINE_SPACING:
    case ESC_LINE_SPACING_72:
    case ESC_ADVANCE:
    case ESC_BOTTOM_MARGIN:
    case ESC_PAGE_LENGTH:
    case ESC_VERTICAL_TAB_CHANNEL:
      paramLength_ = 1;
      state_ = State::Param;
      break;
    case ESC_GRAPHICS_60:
    case ESC_GRAPHICS_120:
    case ESC_GRAPHICS_120_FAST:
    case ESC_GRAPHICS_240:
    case ESC_ABSOLUTE_POSITION:
    case ESC_RELATIVE_POSITION:
      paramLength_ = 2;
      state_ = State::Param;
      break;
    case ESC_GRAPHICS:
    case ESC_EXTENDED:
    case ESC_GRAPHICS_9:
      paramLength_ = 3;
      state_ = State::Param;
      break;
    default:
      /* 不处理的命令：把参数读完忽略；没有参数的命令到此结束。 */
      paramLength_ = ignoredParamCount(command);
      if (paramLength_ > 0) state_ = State::Param;
      break;
  }
}

void PrinterEscp::executeParams() {
  state_ = State::Idle;
  switch (escCommand_) {
    case ESC_GRAPHICS: {
      const int mode = params_[0];
      const std::size_t columns = static_cast<std::size_t>(params_[2]) * 256 + params_[1];
      const DotDensity* found = nullptr;
      for (const DotDensity& density : DOT_DENSITIES) {
        if (density.mode == mode) {
          found = &density;
          break;
        }
      }
      if (!twentyFourPin()) {
        /* 9 针机不认 24 针的密度，也不认不在表里的密度：整条命令连数据一起丢弃。 */
        if (found == nullptr || found->wide) {
          if (columns > 0) {
            dataLength_ = columns * (mode >= 32 ? 3 : 1);
            state_ = State::Skip;
          }
          break;
        }
        startBitmap(found->dpiX, PIN_STEP_9, 8, columns);
        break;
      }
      /* 24 针机不认识的密度按 180 点/英寸的 24 针画。 */
      if (found == nullptr) {
        startBitmap(180, PIN_STEP_24, 24, columns);
      } else if (found->wide) {
        startBitmap(found->dpiX, PIN_STEP_24, 24, columns);
      } else {
        startBitmap(found->dpiX, PIN_STEP_24_EIGHT, 8, columns);
      }
      break;
    }
    case ESC_GRAPHICS_60:
    case ESC_GRAPHICS_120:
    case ESC_GRAPHICS_120_FAST:
    case ESC_GRAPHICS_240: {
      /* 固定密度的 8 针位图：K 是 60、L 与 Y 是 120、Z 是 240 点/英寸。 */
      const int dpiX = escCommand_ == ESC_GRAPHICS_60 ? 60 : escCommand_ == ESC_GRAPHICS_240 ? 240 : 120;
      const std::size_t columns = static_cast<std::size_t>(params_[1]) * 256 + params_[0];
      startBitmap(dpiX, twentyFourPin() ? PIN_STEP_24_EIGHT : PIN_STEP_9, 8, columns);
      break;
    }
    case ESC_LINE_SPACING:
      pen_.lineSpace = unitsToPixels(params_[0]);
      break;
    case ESC_LINE_SPACING_72:
      /* n/72 英寸（24 针机是 n/60 英寸）。 */
      pen_.lineSpace = params_[0] * (twentyFourPin() ? PIN_STEP_24_EIGHT : PIN_STEP_9);
      break;
    case ESC_ADVANCE:
      advance(unitsToPixels(params_[0]));
      break;
    case ESC_ABSOLUTE_POSITION:
      /* 离左边距 n/60 英寸。 */
      pen_.x = (params_[1] * 256 + params_[0]) * (DOTS_PER_INCH / 60);
      break;
    case ESC_RELATIVE_POSITION: {
      /* 相对移动 n/180 英寸（9 针机 n/120 英寸），n 是 16 位补码，不能移到左边距之外。 */
      const int moved = static_cast<std::int16_t>(params_[1] * 256 + params_[0]);
      pen_.x = std::max(0, pen_.x + moved * (DOTS_PER_INCH / (twentyFourPin() ? 180 : 120)));
      break;
    }
    case ESC_PAGE_LENGTH:
      /* ESC C 0 n 的页长单位是英寸，多一个参数。 */
      if (params_[0] == 0 && paramLength_ == 1) {
        paramLength_ = 2;
        state_ = State::Param;
        break;
      }
      /* ESC C n 是 n 行（按当前行距）；设页长同时取消跳过撕纸孔。 */
      if (paramLength_ == 2) {
        if (params_[1] > 0) setPageLength(params_[1] * DOTS_PER_INCH);
      } else {
        setPageLength(params_[0] * pen_.lineSpace);
      }
      skipPerforation_ = 0;
      break;
    case ESC_BOTTOM_MARGIN:
      /* 跳过撕纸孔：页底留出 n 行（按当前行距）。 */
      skipPerforation_ = params_[0] * pen_.lineSpace;
      break;
    case ESC_VERTICAL_TAB_CHANNEL:
      tabListLength_ = 0;
      state_ = State::TabList;
      break;
    case ESC_EXTENDED: {
      /* ESC ( 命令字 长度低字节 长度高字节 数据：数据忽略。 */
      const std::size_t length = static_cast<std::size_t>(params_[2]) * 256 + params_[1];
      if (length > 0) {
        dataLength_ = length;
        state_ = State::Skip;
      }
      break;
    }
    case ESC_GRAPHICS_9: {
      /* ESC ^ 的 9 针位图：每列两个字节，数据忽略。 */
      const std::size_t length = (static_cast<std::size_t>(params_[2]) * 256 + params_[1]) * 2;
      if (length > 0) {
        dataLength_ = length;
        state_ = State::Skip;
      }
      break;
    }
    default:
      /* 不处理的命令：参数已经读完。 */
      break;
  }
}

void PrinterEscp::startBitmap(int dpiX, int pinStep, int pins, std::size_t columns) {
  pen_.columnStep = DOTS_PER_INCH / dpiX;
  pen_.pinStep = pinStep;
  pen_.pins = pins;
  pen_.byteInColumn = 0;
  if (columns == 0) return;
  dataLength_ = columns * static_cast<std::size_t>(pins / 8);
  state_ = State::Bitmap;
}

/* ---------------------------------------------------------------- 画页 */

void PrinterEscp::openPage() {
  const int oldWidth = sheetWidth_;
  const int oldHeight = sheetHeight_;
  sheetWidth_ = twentyFourPin() && output_.paper() == hw::PrinterPaper::Wide ? WIDE_PAGE_WIDTH : NARROW_PAGE_WIDTH;
  sheetHeight_ = pageLength_;
  if (!nextBits_.empty() && oldWidth == sheetWidth_ && oldHeight == sheetHeight_) {
    bits_ = std::move(nextBits_);
  } else {
    bits_.assign(rowBytesOf(sheetWidth_) * static_cast<std::size_t>(sheetHeight_), 0);
    if (!nextBits_.empty()) copySheet(nextBits_, oldWidth, oldHeight, bits_, sheetWidth_, sheetHeight_);
  }
  nextBits_.clear();
  hasInk_ = nextHasInk_;
  nextHasInk_ = false;
  dirty_ = hasInk_;
  previewed_ = false;
  pageOpen_ = true;
}

void PrinterEscp::closePage() {
  if (!pageOpen_) return;
  /* 停在撕纸位置输出过、之后又没有新内容的，不再输出。 */
  const bool pending = hasInk_ && (dirty_ || !previewed_);
  hw::PrintedPage page;
  if (pending) {
    page.width = static_cast<unsigned>(sheetWidth_);
    page.height = static_cast<unsigned>(sheetHeight_);
    page.rows = std::move(bits_);
    page.continued = previewed_;
    if (!previewed_) ++pagesOutput_;
  }
  pageOpen_ = false;
  hasInk_ = false;
  dirty_ = false;
  previewed_ = false;
  bits_.clear();
  bits_.shrink_to_fit();
  if (pending) output_.outputPage(std::move(page));
}

void PrinterEscp::nextSheet() {
  closePage();
  openPage();
}

void PrinterEscp::ejectAll() {
  closePage();
  if (nextHasInk_) {
    openPage();
    closePage();
  }
  nextBits_.clear();
  nextBits_.shrink_to_fit();
  nextHasInk_ = false;
  pen_.x = 0;
  pen_.y = 0;
}

void PrinterEscp::showAtTearOff() {
  if (!pageOpen_ || !hasInk_ || !dirty_) return;
  hw::PrintedPage page;
  page.width = static_cast<unsigned>(sheetWidth_);
  page.height = static_cast<unsigned>(sheetHeight_);
  page.rows = bits_;
  page.continued = previewed_;
  if (!previewed_) ++pagesOutput_;
  previewed_ = true;
  dirty_ = false;
  output_.outputPage(std::move(page));
}

void PrinterEscp::resetModes() {
  pen_.lineSpace = DEFAULT_LINE_SPACE;
  pen_.cellWidth = DEFAULT_CELL_WIDTH;
  pen_.condensed = false;
  skipPerforation_ = 0;
  setPageLength(DEFAULT_PAGE_LENGTH);
}

void PrinterEscp::setPageLength(int pixels) {
  pageLength_ = std::clamp(pixels, DOTS_PER_INCH, MAX_PAGE_LENGTH);
  if (!pageOpen_ || pageLength_ == sheetHeight_) return;
  /* 当前这张纸跟着变长或变短，已经落在下一张纸上的点仍从下一张的顶边算起。 */
  const std::size_t size = rowBytesOf(sheetWidth_) * static_cast<std::size_t>(pageLength_);
  bits_.resize(size, 0);
  if (!nextBits_.empty()) nextBits_.resize(size, 0);
  sheetHeight_ = pageLength_;
}

void PrinterEscp::advance(int pixels) {
  pen_.y += pixels;
  if (!pageOpen_) return;
  /* 跳过撕纸孔：越过页底留出的几行就直接走到下一张纸的页首。 */
  if (skipPerforation_ > 0 && TOP_MARGIN + pen_.y > sheetHeight_ - skipPerforation_) {
    nextSheet();
    pen_.y = 0;
    return;
  }
  /* 越过撕纸孔：这张纸写满，接着画下一张，打印头的横向位置与各种设置不变。 */
  while (TOP_MARGIN + pen_.y >= sheetHeight_) {
    const int height = sheetHeight_;
    nextSheet();
    pen_.y -= height;
  }
}

int PrinterEscp::characterWidth() const {
  return pen_.condensed ? pen_.cellWidth * CONDENSED_NUMERATOR / CONDENSED_DENOMINATOR : pen_.cellWidth;
}

void PrinterEscp::drawBits(std::uint8_t data) {
  /* 超出可打印宽度的列丢弃。 */
  if (pageOpen_ && pen_.x < printableWidth()) {
    const int firstPin = pen_.byteInColumn * 8;
    /* 24 针机的 8 针位图：每个点用相邻的 3 根针一起打，8 位正好占满针头，纵向连成实心。 */
    const int pinsPerDot = twentyFourPin() && pen_.pins == 8 ? 3 : 1;
    const int stepInDot = pen_.pinStep / pinsPerDot;
    for (int bit = 0; bit < 8; ++bit) {
      if ((data & (0x80 >> bit)) == 0) continue;
      for (int part = 0; part < pinsPerDot; ++part) dot(LEFT_MARGIN + pen_.x, TOP_MARGIN + pen_.y + (firstPin + bit) * pen_.pinStep + part * stepInDot);
    }
  }
  if (++pen_.byteInColumn >= pen_.pins / 8) {
    pen_.byteInColumn = 0;
    pen_.x += pen_.columnStep;
  }
}

void PrinterEscp::printCharacter(std::uint8_t character) {
  const int width = characterWidth();
  /* 这一行放不下这个字符：先回车换行。 */
  if (pen_.x > 0 && pen_.x + width > printableWidth()) {
    advance(pen_.lineSpace);
    pen_.x = 0;
  }
  if (character != ' ' && pageOpen_) {
    const std::uint8_t* glyph = &fonts::FONT8X8[static_cast<std::size_t>(character - fonts::FONT8X8_FIRST) * fonts::FONT8X8_ROWS];
    const bool fine = twentyFourPin();
    const int columnWidth = std::max(TEXT_DOT_STEP_24, width / COLUMN_WIDTH_DIVISOR);
    const int left = LEFT_MARGIN + pen_.x + (width - GLYPH_COLUMNS * columnWidth) / 3;
    const int pinStep = fine ? PIN_STEP_24 : TEXT_PIN_STEP_9;
    for (int row = 0; row < static_cast<int>(fonts::FONT8X8_ROWS); ++row) {
      /* 24 针机每个字模行占 2 或 3 根针，9 针机每行占 1 根。 */
      const int firstPin = fine ? row * TEXT_PINS_NUMERATOR / TEXT_PINS_DENOMINATOR : row;
      const int endPin = fine ? (row + 1) * TEXT_PINS_NUMERATOR / TEXT_PINS_DENOMINATOR : row + 1;
      for (int column = 0; column < GLYPH_COLUMNS; ++column) {
        if (((glyph[row] >> column) & 1) == 0) continue;
        /* 24 针机在一个字形列的宽度里每隔 1/360 英寸打一个点，9 针机打一个点。 */
        for (int offset = 0; offset < columnWidth; offset += fine ? TEXT_DOT_STEP_24 : columnWidth) {
          for (int pin = firstPin; pin < endPin; ++pin) dot(left + column * columnWidth + offset, TOP_MARGIN + pen_.y + pin * pinStep);
        }
      }
    }
  }
  pen_.x += width;
}

void PrinterEscp::dot(int centerX, int sheetY) {
  const DotShape& shape = twentyFourPin() ? SHAPE_24 : SHAPE_9;
  for (int dy = -shape.radius; dy <= shape.radius; ++dy) {
    const int row = sheetY + dy;
    if (row < 0 || row >= 2 * sheetHeight_) continue;
    const int half = shape.half[static_cast<std::size_t>(dy < 0 ? -dy : dy)];
    if (row < sheetHeight_) {
      if (fillRun(bits_, row, centerX - half, centerX + half)) hasInk_ = dirty_ = true;
      continue;
    }
    /* 跨过撕纸孔的部分落在下一张纸上。 */
    if (nextBits_.empty()) nextBits_.assign(rowBytesOf(sheetWidth_) * static_cast<std::size_t>(sheetHeight_), 0);
    if (fillRun(nextBits_, row - sheetHeight_, centerX - half, centerX + half)) nextHasInk_ = true;
  }
}

bool PrinterEscp::fillRun(std::vector<std::uint8_t>& sheet, int row, int first, int last) const {
  first = std::max(first, 0);
  last = std::min(last, sheetWidth_ - 1);
  if (first > last) return false;
  std::uint8_t* line = &sheet[static_cast<std::size_t>(row) * rowBytesOf(sheetWidth_)];
  for (int x = first; x <= last;) {
    const int byte = x >> 3;
    const int lastInByte = std::min(7, last - (byte << 3));
    line[byte] = static_cast<std::uint8_t>(line[byte] | ((0xFF >> (x & 7)) & (0xFF << (7 - lastInByte))));
    x = (byte + 1) << 3;
  }
  return true;
}

}  /* namespace ember::logic::hardware */
