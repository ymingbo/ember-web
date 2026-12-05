/*
 * ------------------------------------------------------------------------
 * 名称：nametable-font-test.cpp
 * 说明：字库显示电路的测试：关闭时不接管；单平面按图案地址折半取字模；
 *       字库页方式按名称表页 1 里的字节取字模，页为 1 时仍按窗口读取；精灵在方式 2 下仍按单平面。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：背景图块的取指顺序是名称表字节、属性字节、两次图案读取。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>

#include "contracts/hardware/mapper-circuit.hpp"
#include "logic/hardware/mapper-chips/nametable-font/nametable-font.hpp"

namespace {

using ember::contracts::hardware::VideoSource;
using ember::logic::hardware::mapper_chips::NametableFont;

/** 名称表由测试给出；图案 ROM 记录请求的偏移，并把偏移的低 8 位当作内容返回。 */
class FakeSource final : public VideoSource {
 public:
  [[nodiscard]] std::uint8_t nametable(std::uint16_t address) const override {
    const auto found = nametableBytes.find(address);
    return found == nametableBytes.end() ? std::uint8_t{0} : found->second;
  }
  [[nodiscard]] std::uint8_t characterRom(std::size_t offset) const override {
    lastOffset = offset;
    return static_cast<std::uint8_t>(offset & 0xFF);
  }
  [[nodiscard]] std::uint8_t characterRam(std::size_t) const override { return 0; }
  std::map<std::uint16_t, std::uint8_t> nametableBytes;
  mutable std::size_t lastOffset{0};
};

/** 一个背景图块的取指：名称表字节、属性字节。 */
void fetchTile(NametableFont& chip, std::uint16_t nametableAddress) {
  chip.onVideoAddress(nametableAddress);
  chip.onVideoAddress(0x23C0);
}

TEST(NametableFont, ClosedCircuitTakesNothingOver) {
  NametableFont chip;
  FakeSource source;
  chip.reset();
  fetchTile(chip, 0x2005);
  chip.onVideoAddress(0x0150);
  EXPECT_FALSE(chip.readVideo(0x0150, source).has_value());
}

TEST(NametableFont, AModeAboveThreeClosesTheCircuit) {
  NametableFont chip;
  FakeSource source;
  chip.reset();
  chip.writeRegister(0, 1);
  chip.writeRegister(0, 4);
  fetchTile(chip, 0x2005);
  chip.onVideoAddress(0x0150);
  EXPECT_FALSE(chip.readVideo(0x0150, source).has_value()) << "方式只有 0 到 3，其他值当作关闭";
}

TEST(NametableFont, SinglePlaneFoldsTheAddressIntoOnePlaneAndUsesBitThreeAsTheSecondHalf) {
  NametableFont chip;
  FakeSource source;
  chip.reset();
  chip.writeRegister(0, 1);
  chip.onVideoAddress(0x0018);
  ASSERT_TRUE(chip.readVideo(0x0018, source).has_value());
  EXPECT_EQ(source.lastOffset, 0x10008U);
  chip.onVideoAddress(0x1010);
  ASSERT_TRUE(chip.readVideo(0x1010, source).has_value());
  EXPECT_EQ(source.lastOffset, 0x808U);
}

TEST(NametableFont, PagedPlaneTakesTheHighBitsFromTheSamePositionOnPageOne) {
  NametableFont chip;
  FakeSource source;
  source.nametableBytes[0x2405] = 0x41;
  chip.reset();
  chip.writeRegister(0, 2);
  fetchTile(chip, 0x2005);
  chip.onVideoAddress(0x0150);
  ASSERT_TRUE(chip.readVideo(0x0150, source).has_value());
  EXPECT_EQ(source.lastOffset, (0x01U << 11) | 0xA8U);
}

TEST(NametableFont, PagedPlaneLeavesSpritesOnTheSinglePlane) {
  NametableFont chip;
  FakeSource source;
  source.nametableBytes[0x2405] = 0x41;
  chip.reset();
  chip.writeRegister(0, 2);
  chip.onVideoAddress(0x2005);
  chip.onVideoAddress(0x0018);
  ASSERT_TRUE(chip.readVideo(0x0018, source).has_value());
  EXPECT_EQ(source.lastOffset, 0x10008U);
}

TEST(NametableFont, PagedMonoReadsOneSixteenByteTileAndTheSecondPlaneIsEmpty) {
  NametableFont chip;
  FakeSource source;
  source.nametableBytes[0x2405] = 0x25;
  chip.reset();
  chip.writeRegister(0, 3);
  fetchTile(chip, 0x2005);
  chip.onVideoAddress(0x0150);
  ASSERT_TRUE(chip.readVideo(0x0150, source).has_value());
  EXPECT_EQ(source.lastOffset, 0x5158U);
  chip.onVideoAddress(0x0158);
  const auto empty = chip.readVideo(0x0158, source);
  ASSERT_TRUE(empty.has_value());
  EXPECT_EQ(*empty, 0);
}

TEST(NametableFont, PagedMonoPageOneAndSpritesFallBackToTheWindows) {
  NametableFont chip;
  FakeSource source;
  source.nametableBytes[0x2405] = 0x01;
  chip.reset();
  chip.writeRegister(0, 3);
  fetchTile(chip, 0x2005);
  chip.onVideoAddress(0x0150);
  EXPECT_FALSE(chip.readVideo(0x0150, source).has_value());
  source.nametableBytes[0x2405] = 0x25;
  chip.onVideoAddress(0x2005);
  chip.onVideoAddress(0x0150);
  EXPECT_FALSE(chip.readVideo(0x0150, source).has_value());
}

}  /* namespace */
