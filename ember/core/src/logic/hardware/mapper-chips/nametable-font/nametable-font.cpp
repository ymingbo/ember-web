/*
 * ------------------------------------------------------------------------
 * 名称：nametable-font.cpp
 * 说明：字库显示电路的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/mapper-chips/nametable-font/nametable-font.hpp"

namespace ember::logic::hardware::mapper_chips {

namespace {

/** 名称表页内偏移。 */
constexpr std::uint16_t PAGE_MASK = 0x3FF;
/** 名称表页 1 的起点：字库页的号放在这一页里与图块同位置的字节里。 */
constexpr std::uint16_t PAGE_ONE = 0x2400;
/** 方式编号。 */
constexpr std::uint8_t MODE_OFF = 0;
constexpr std::uint8_t MODE_SINGLE_PLANE = 1;
constexpr std::uint8_t MODE_PAGED_PLANE = 2;
constexpr std::uint8_t MODE_PAGED_MONO = 3;
/** 图案地址里的位：位 3 选平面，位 0-2 是字模里的行，位 4-12（带位 12）与位 4-11 是图块号。 */
constexpr std::uint16_t PLANE_BIT = 0x08;
constexpr std::uint16_t ROW_MASK = 0x07;
constexpr std::uint16_t TILE_BITS_WITH_TABLE = 0x1FF0;
constexpr std::uint16_t TILE_BITS = 0x0FF0;
/** 位 3 在单平面里换到的位（选高低两个 64K）。 */
constexpr unsigned PLANE_TO_HALF_SHIFT = 13;
/** 字库页字节：单色方式用低 5 位作页号、位 5 选平面；单平面方式用低 6 位作页号。 */
constexpr std::uint8_t MONO_PAGE_MASK = 0x1F;
constexpr std::uint8_t MONO_PLANE_BIT = 0x20;
constexpr std::uint8_t PLANE_PAGE_MASK = 0x3F;
/** 字库页号为 1 时按普通图块显示。 */
constexpr std::uint8_t PLAIN_PAGE = 1;
/** 一页字模的大小（位数）：单色方式 256 个图块，单平面方式 2K。 */
constexpr unsigned MONO_PAGE_SHIFT = 8;
constexpr unsigned PLANE_PAGE_SHIFT = 11;
/** 一个图块 16 字节。 */
constexpr unsigned TILE_SHIFT = 4;
constexpr std::size_t TILE_NUMBER_MASK = 0xFF;

/** 单平面：图案地址的位 3 选高低两个 64K，其余位折半后落在一个平面里。 */
std::size_t singlePlaneOffset(std::uint16_t address) {
  return (static_cast<std::size_t>(address & PLANE_BIT) << PLANE_TO_HALF_SHIFT) | ((address & TILE_BITS_WITH_TABLE) >> 1) | (address & ROW_MASK);
}

}  /* namespace */

void NametableFont::reset() {
  mode_ = MODE_OFF;
  fetch_.reset();
}

void NametableFont::writeRegister(std::uint16_t address, std::uint8_t value) {
  static_cast<void>(address);
  mode_ = value <= MODE_PAGED_MONO ? value : MODE_OFF;
}

/** 按方式从图案 ROM 取字模，字库页取自名称表页 1 里与图块同位置的字节。 */
std::optional<std::uint8_t> NametableFont::readVideo(std::uint16_t address, const contracts::hardware::VideoSource& source) const {
  if (mode_ == MODE_OFF || address >= shared::video::PATTERN_TABLE_END) return std::nullopt;
  const bool backgroundFetch = fetch_.background();
  const std::uint8_t page = source.nametable(static_cast<std::uint16_t>(PAGE_ONE | (fetch_.tileAddress() & PAGE_MASK)));
  if (mode_ == MODE_PAGED_MONO) {
    if (!backgroundFetch || page == PLAIN_PAGE) return std::nullopt;
    if ((address & PLANE_BIT) != 0) return std::uint8_t{0};
    const std::size_t tile = (static_cast<std::size_t>(page & MONO_PAGE_MASK) << MONO_PAGE_SHIFT) | ((address >> TILE_SHIFT) & TILE_NUMBER_MASK);
    return source.characterRom((tile << TILE_SHIFT) | ((page & MONO_PLANE_BIT) != 0 ? PLANE_BIT : 0U) | (address & ROW_MASK));
  }
  if (mode_ == MODE_PAGED_PLANE && backgroundFetch) {
    const std::size_t high = page & PLANE_PAGE_MASK;
    return source.characterRom((high << PLANE_PAGE_SHIFT) | ((address & TILE_BITS) >> 1) | (address & ROW_MASK));
  }
  return source.characterRom(singlePlaneOffset(address));
}

std::size_t NametableFont::bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const {
  static_cast<void>(space);
  static_cast<void>(address);
  return 0;
}

unsigned NametableFont::bank(contracts::hardware::BankSpace space, std::uint16_t address) const {
  static_cast<void>(space);
  static_cast<void>(address);
  return 0;
}

std::vector<contracts::hardware::CircuitStateField> NametableFont::state() const { return {{"mode", mode_, "显示方式（0 关闭，1 单平面，2 字库页单平面，3 字库页单色）"}}; }

}  /* namespace ember::logic::hardware::mapper_chips */
