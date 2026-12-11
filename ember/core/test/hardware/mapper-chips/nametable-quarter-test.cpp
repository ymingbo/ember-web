/*
 * ------------------------------------------------------------------------
 * 名称：nametable-quarter-test.cpp
 * 说明：按名称表分四带读图案的显示电路的测试：
 *       位图模式下背景的图案读取取自当前带的 4K 单元，精灵、关闭时与图案表之外的读取不接管。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：背景图块的取指顺序是名称表字节、属性字节、两次图案读取。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>

#include "contracts/hardware/mapper-circuit.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "logic/hardware/mapper-chips/nametable-quarter/nametable-quarter.hpp"

namespace {

using ember::contracts::hardware::StateReader;
using ember::contracts::hardware::StateWriter;
using ember::contracts::hardware::VideoSource;
using ember::logic::hardware::mapper_chips::NametableQuarter;

/** 记录图案 RAM 请求的偏移，并把偏移的低 8 位当作内容返回。 */
class RecordingSource final : public VideoSource {
 public:
  [[nodiscard]] std::uint8_t nametable(std::uint16_t) const override { return 0; }
  [[nodiscard]] std::uint8_t characterRom(std::size_t) const override { return 0; }
  [[nodiscard]] std::uint8_t characterRam(std::size_t offset) const override {
    lastOffset = offset;
    return static_cast<std::uint8_t>(offset & 0xFF);
  }
  mutable std::size_t lastOffset{0};
};

/** 一个背景图块的取指：名称表字节、属性字节。 */
void fetchTile(NametableQuarter& chip, std::uint16_t nametableAddress) {
  chip.onVideoAddress(nametableAddress);
  chip.onVideoAddress(static_cast<std::uint16_t>((nametableAddress & 0x2C00) | 0x3C0));
}

TEST(NametableQuarter, BackgroundPatternsComeFromTheUnitOfTheCurrentQuarter) {
  NametableQuarter chip;
  RecordingSource source;
  chip.reset();
  chip.writeRegister(0, 1);
  fetchTile(chip, 0x2205);
  chip.onVideoAddress(0x1003);
  const auto value = chip.readVideo(0x1003, source);
  ASSERT_TRUE(value.has_value());
  EXPECT_EQ(source.lastOffset, 0x4000U + 2U * 0x1000U + 0x003U);
  EXPECT_EQ(*value, 0x03);
}

TEST(NametableQuarter, TheFirstPatternTableUsesTheFirstHalf) {
  NametableQuarter chip;
  RecordingSource source;
  chip.reset();
  chip.writeRegister(0, 1);
  fetchTile(chip, 0x2105);
  chip.onVideoAddress(0x0150);
  ASSERT_TRUE(chip.readVideo(0x0150, source).has_value());
  EXPECT_EQ(source.lastOffset, 1U * 0x1000U + 0x150U);
}

TEST(NametableQuarter, SpritesAndAClosedCircuitAreNotTakenOver) {
  NametableQuarter chip;
  RecordingSource source;
  chip.reset();
  chip.onVideoAddress(0x2005);
  chip.onVideoAddress(0x0150);
  EXPECT_FALSE(chip.readVideo(0x0150, source).has_value());
  chip.writeRegister(0, 1);
  chip.onVideoAddress(0x2005);
  chip.onVideoAddress(0x0150);
  EXPECT_FALSE(chip.readVideo(0x0150, source).has_value());
}

TEST(NametableQuarter, SavedBitmapModeAndFetchProgressComeBack) {
  NametableQuarter saver;
  saver.reset();
  saver.writeRegister(0, 1);
  fetchTile(saver, 0x2205);
  StateWriter out;
  saver.saveState(out);

  NametableQuarter loader;
  loader.reset();
  StateReader in(out.data());
  loader.loadState(in);
  EXPECT_NO_THROW(in.finish());
  RecordingSource source;
  loader.onVideoAddress(0x1003);
  const auto value = loader.readVideo(0x1003, source);
  ASSERT_TRUE(value.has_value()) << "读档后要继续认出属性字节之后的背景图案读取";
  EXPECT_EQ(source.lastOffset, 0x4000U + 2U * 0x1000U + 0x003U);
}

TEST(NametableQuarter, AFetchProgressOutOfRangeIsRefused) {
  StateWriter out;
  out.section(ember::contracts::hardware::stateTag("NTQT"));
  out.boolean(true);
  out.u16(0);
  out.u8(3);
  out.boolean(false);
  NametableQuarter chip;
  StateReader in(out.data());
  EXPECT_THROW(chip.loadState(in), ember::shared::CoreError);
}

}  /* namespace */
