/*
 * ------------------------------------------------------------------------
 * 名称：printer-text.cpp
 * 说明：文本转位图的打印适配的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：字模是公有领域的 font8x8 的 ASCII $20-$7E（每个字符 8 行，每行低 7 位，位 0 在最左）。
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/printer-text/printer-text.hpp"

#include "shared/fonts/font8x8.hpp"

namespace ember::logic::hardware {

namespace {

constexpr std::uint8_t CHAR_LF = 0x0A;
constexpr std::uint8_t CHAR_FF = 0x0C;
constexpr std::uint8_t CHAR_CR = 0x0D;
constexpr std::uint8_t CHAR_ESC = 0x1B;
constexpr std::uint8_t FIRST_PRINTABLE = shared::fonts::FONT8X8_FIRST;
constexpr std::uint8_t LAST_PRINTABLE = shared::fonts::FONT8X8_LAST;
constexpr std::size_t GLYPH_ROWS = shared::fonts::FONT8X8_ROWS;
/** ESC * 的点密度：1 是 120×72 点/英寸、8 针。 */
constexpr std::uint8_t DENSITY_120_72 = 1;

}  // namespace

PrinterText::PrinterText(contracts::hardware::ParallelPort& port) : port_(port) {}

void PrinterText::write(std::uint8_t value) {
  value &= 0x7F;
  if (value >= FIRST_PRINTABLE && value <= LAST_PRINTABLE) {
    if (columns_.size() >= LINE_CHARACTERS * CHARACTER_COLUMNS) {
      flushLine();
      port_.writeData(CHAR_LF);
    }
    const std::size_t glyph = static_cast<std::size_t>(value - FIRST_PRINTABLE) * GLYPH_ROWS;
    for (std::size_t column = 0; column < CHARACTER_COLUMNS; ++column) {
      std::uint8_t bits = 0;
      for (std::size_t row = 0; row < GLYPH_ROWS; ++row) {
        if (((shared::fonts::FONT8X8[glyph + row] >> column) & 1U) != 0) bits = static_cast<std::uint8_t>(bits | (0x80U >> row));
      }
      columns_.push_back(bits);
    }
    return;
  }
  switch (value) {
    case CHAR_CR:
      /* 位图打完后打印头停在行尾，回车要让它回到左端。 */
      flushLine();
      port_.writeData(CHAR_CR);
      break;
    case CHAR_LF:
      flushLine();
      port_.writeData(CHAR_LF);
      break;
    case CHAR_FF:
      flushLine();
      port_.writeData(CHAR_FF);
      break;
    default:
      break;
  }
}

void PrinterText::flushLine() {
  if (columns_.empty()) return;
  const std::size_t count = columns_.size();
  port_.writeData(CHAR_ESC);
  port_.writeData('*');
  port_.writeData(DENSITY_120_72);
  port_.writeData(static_cast<std::uint8_t>(count & 0xFFU));
  port_.writeData(static_cast<std::uint8_t>(count >> 8));
  for (const std::uint8_t column : columns_) port_.writeData(column);
  columns_.clear();
}

}  // namespace ember::logic::hardware
