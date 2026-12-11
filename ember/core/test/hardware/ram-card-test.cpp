/*
 * ------------------------------------------------------------------------
 * 名称：ram-card-test.cpp
 * 说明：汉卡的测试：设备选择地址、窗口与块选择、预装的字库内容（GB2312 一级汉字逐字核对）、奇数地址允许写与偶数地址禁止写、写入落在当前块与 bank、复位与上电。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-03
 * 备注：槽 4，设备选择地址是 $C0C0-$C0CF，传给卡的偏移是 $C000 起的低 8 位；
 *       字库的期望内容由内置汉字字库（cec_font）独立算出，与生成脚本的算法各写一份。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <vector>

#include "bootstrap/machines/cec/cec-font.hpp"
#include "bootstrap/machines/common/ram-card.hpp"

namespace {

using ember::bootstrap::RamCard128;
namespace font = ember::bootstrap::cec_font;

constexpr std::uint8_t BANK2_DRIVE = 0xC3;
constexpr std::uint8_t BANK2_RELEASE = 0xC2;
constexpr std::uint8_t BANK1_DRIVE = 0xCB;
constexpr std::uint8_t BLOCK_SELECT_BASE = 0xC4;
constexpr std::size_t GLYPH_BYTES = 32;
constexpr unsigned FIRST_ZONE = 16;
constexpr unsigned LAST_ZONE = 55;
constexpr unsigned SLOTS_PER_ZONE = 100;
constexpr unsigned CHARS_PER_ZONE = 94;
/** 一级汉字共 3755 个，到 55 区 89 位为止，55 区后 5 个位置是空的。 */
constexpr unsigned LAST_POSITION_IN_LAST_ZONE = 89;

/** 内置字库里第 index 号字模换成汉字程序读的列优先记录：第 c + 1 列放字模第 c 列，第 0 列留空。 */
std::array<std::uint8_t, GLYPH_BYTES> expectedRecord(std::size_t index) {
  std::array<std::uint8_t, GLYPH_BYTES> record{};
  const auto pixel = [&](unsigned row, unsigned column) {
    const std::uint8_t byte = font::HANZI_FONT[index * GLYPH_BYTES + row * 2 + (column >= 8 ? 1 : 0)];
    return (byte >> (column % 8)) & 1;
  };
  for (unsigned column = 0; column < 15; ++column) {
    for (unsigned row = 0; row < 8; ++row) {
      record[(column + 1) * 2] |= static_cast<std::uint8_t>(pixel(row, column) << row);
      record[(column + 1) * 2 + 1] |= static_cast<std::uint8_t>(pixel(row + 8, column) << row);
    }
  }
  return record;
}

TEST(RamCard128, OwnsOnlyItsSlotsDeviceSelectAddresses) {
  const RamCard128 card(4);
  EXPECT_TRUE(card.ownsRegister(0xC0));
  EXPECT_TRUE(card.ownsRegister(0xCF));
  EXPECT_FALSE(card.ownsRegister(0xB0));
  EXPECT_FALSE(card.ownsRegister(0xD0));
}

TEST(RamCard128, DrivesTheWindowOnlyForModesZeroAndThree) {
  RamCard128 card(4);
  card.powerOn();
  EXPECT_FALSE(card.drivesWindow());
  card.access(BANK2_DRIVE);
  EXPECT_TRUE(card.drivesWindow());
  card.access(BANK2_RELEASE);
  EXPECT_FALSE(card.drivesWindow());
  card.access(0xC0);
  EXPECT_TRUE(card.drivesWindow());
  card.access(0xC1);
  EXPECT_FALSE(card.drivesWindow());
  // 选块不改窗口状态
  card.access(BANK2_DRIVE);
  card.access(0xCD);
  EXPECT_TRUE(card.drivesWindow());
}

TEST(RamCard128, WindowOffsetsFollowTheBlockAndTheBank) {
  RamCard128 card(4);
  card.powerOn();
  card.access(BANK2_DRIVE);
  EXPECT_EQ(card.offset(0xD000), 0x1000U) << "bank 2 在块的第二个 4K";
  EXPECT_EQ(card.offset(0xE000), 0x2000U) << "$E000 以上不分 bank";
  EXPECT_EQ(card.offset(0xFFFF), 0x3FFFU);
  card.access(BANK1_DRIVE);
  EXPECT_EQ(card.offset(0xD000), 0U) << "bank 1 在块的起点";
  EXPECT_EQ(card.offset(0xE000), 0x2000U);
  // 块号 = 地址位 1..0 加上地址位 3 左移一位：$C0C4-$C0C7 是块 0-3，$C0CC-$C0CF 是块 4-7
  for (unsigned block = 0; block < RamCard128::BLOCK_COUNT; ++block) {
    card.access(static_cast<std::uint8_t>(BLOCK_SELECT_BASE + (block & 3U) + ((block & 4U) != 0 ? 8U : 0U)));
    EXPECT_EQ(card.block(), block);
    EXPECT_EQ(card.offset(0xD000), block * RamCard128::BLOCK_SIZE);
  }
}

TEST(RamCard128, ACharacterCodeReachesItsGlyphThroughTheWindow) {
  RamCard128 card(4);
  card.powerOn();
  // 汉字码 $80 $E4：E = $80，D = $E4；组 0、段 0、行 4、序 3，槽号 19，是 16 区 20 位
  card.access(0xC4);
  card.access(BANK1_DRIVE);
  const std::size_t offset = card.offset(0xD000 + 4 * 128 + 3 * 32);
  EXPECT_EQ(offset, 19U * GLYPH_BYTES);
  const auto expected = expectedRecord(256 + CHARS_PER_ZONE * (FIRST_ZONE - 7) + 20 - 1);
  for (std::size_t i = 0; i < GLYPH_BYTES; ++i) EXPECT_EQ(card.memory()[offset + i], expected[i]) << "字节 " << i;
}

TEST(RamCard128, EveryGb2312LevelOneCharacterIsInItsSlot) {
  RamCard128 card(4);
  card.powerOn();
  unsigned checked = 0;
  for (unsigned zone = FIRST_ZONE; zone <= LAST_ZONE; ++zone) {
    for (unsigned position = 1; position <= CHARS_PER_ZONE; ++position) {
      const std::size_t slot = (zone - FIRST_ZONE) * SLOTS_PER_ZONE + position - 1;
      const auto expected = expectedRecord(256 + CHARS_PER_ZONE * (zone - 7) + position - 1);
      for (std::size_t i = 0; i < GLYPH_BYTES; ++i) {
        ASSERT_EQ(card.memory()[slot * GLYPH_BYTES + i], expected[i]) << zone << " 区 " << position << " 位 字节 " << i;
      }
      ++checked;
    }
  }
  EXPECT_EQ(checked, 3760U) << "40 个区各 94 个位置，包括 55 区末尾的 5 个空位";
}

TEST(RamCard128, SlotsOutsideTheCharactersAreBlank) {
  RamCard128 card(4);
  card.powerOn();
  for (unsigned zone = FIRST_ZONE; zone <= LAST_ZONE; ++zone) {
    for (unsigned position = CHARS_PER_ZONE + 1; position <= SLOTS_PER_ZONE; ++position) {
      const std::size_t slot = (zone - FIRST_ZONE) * SLOTS_PER_ZONE + position - 1;
      for (std::size_t i = 0; i < GLYPH_BYTES; ++i) ASSERT_EQ(card.memory()[slot * GLYPH_BYTES + i], 0) << zone << " 区 " << position << " 位";
    }
  }
  for (std::size_t i = (LAST_ZONE - FIRST_ZONE + 1) * SLOTS_PER_ZONE * GLYPH_BYTES; i < RamCard128::MEMORY_SIZE; ++i) ASSERT_EQ(card.memory()[i], 0);
}

TEST(RamCard128, EveryLevelOneGlyphHasABlankFirstColumnAndSomePixels) {
  RamCard128 card(4);
  card.powerOn();
  unsigned characters = 0;
  for (unsigned zone = FIRST_ZONE; zone <= LAST_ZONE; ++zone) {
    const unsigned last = zone == LAST_ZONE ? LAST_POSITION_IN_LAST_ZONE : CHARS_PER_ZONE;
    for (unsigned position = 1; position <= last; ++position) {
      ++characters;
      const std::size_t base = ((zone - FIRST_ZONE) * SLOTS_PER_ZONE + position - 1) * GLYPH_BYTES;
      ASSERT_EQ(card.memory()[base], 0) << zone << " 区 " << position << " 位";
      ASSERT_EQ(card.memory()[base + 1], 0) << zone << " 区 " << position << " 位";
      bool anyPixel = false;
      for (std::size_t i = 2; i < GLYPH_BYTES; ++i) anyPixel = anyPixel || card.memory()[base + i] != 0;
      ASSERT_TRUE(anyPixel) << zone << " 区 " << position << " 位没有任何点";
    }
  }
  EXPECT_EQ(characters, 3755U);
}

TEST(RamCard128, SoftResetTurnsTheWindowAndWritesOffAndKeepsTheContents) {
  RamCard128 card(4);
  card.powerOn();
  card.access(0xCD);
  card.access(BANK1_DRIVE);
  card.write(0xD000, 0x5A);
  const auto before = card.memory();
  card.reset();
  EXPECT_FALSE(card.drivesWindow());
  EXPECT_FALSE(card.writesRam());
  EXPECT_EQ(card.block(), 0U);
  EXPECT_EQ(card.memory(), before) << "复位不清内存，写进去的内容还在";
}

TEST(RamCard128, OddAddressesAllowWritesAndEvenAddressesForbidThem) {
  RamCard128 card(4);
  card.powerOn();
  EXPECT_FALSE(card.writesRam());
  card.access(BANK2_DRIVE);
  EXPECT_TRUE(card.writesRam());
  card.access(BANK2_RELEASE);
  EXPECT_FALSE(card.writesRam());
  card.access(0xC1);
  EXPECT_TRUE(card.writesRam()) << "奇数地址允许写，与窗口是否由卡驱动无关";
  card.access(0xC0);
  EXPECT_FALSE(card.writesRam());
  // 选块不改写允许
  card.access(BANK2_DRIVE);
  card.access(0xCC);
  EXPECT_TRUE(card.writesRam());
}

TEST(RamCard128, WritesLandInTheSelectedBlockAndBankAndPowerOnRestoresTheLibrary) {
  RamCard128 card(4);
  card.powerOn();
  const std::vector<std::uint8_t> library = card.memory();
  card.access(0xCE);  // 选块 6
  card.access(BANK1_DRIVE);
  card.write(0xD010, 0xA5);
  EXPECT_EQ(card.memory()[6 * RamCard128::BLOCK_SIZE + 0x10], 0xA5) << "bank 1 在块的起点";
  card.access(BANK2_DRIVE);
  card.write(0xD010, 0x5A);
  EXPECT_EQ(card.memory()[6 * RamCard128::BLOCK_SIZE + 0x1010], 0x5A) << "bank 2 在块的第二个 4K";
  card.write(0xE010, 0x3C);
  EXPECT_EQ(card.memory()[6 * RamCard128::BLOCK_SIZE + 0x2010], 0x3C) << "$E000 以上不分 bank";
  card.powerOn();
  EXPECT_EQ(card.memory(), library) << "上电重新装入字库";
}

}  // namespace
