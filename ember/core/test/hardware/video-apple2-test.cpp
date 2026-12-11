/*
 * ------------------------------------------------------------------------
 * 名称：video-apple2-test.cpp
 * 说明：苹果 II 类视频生成器周期级渲染的测试：同一行内切换文本与低分辨率各自生效、
 *       每行 65 个周期（含行末拉长周期）与每帧 262 行的节拍、高分辨率每行最后一个字节的显示、
 *       接上字符发生器 ROM 后文本字模的取法、80 列文本、双低分辨率与双高分辨率（辅存取字节、色块与单色）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：显示来源的主存返回固定字节，模式可在帧中间切换；用调度器逐周期推进核对画面。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "logic/hardware/scheduler/master-scheduler.hpp"
#include "logic/hardware/video-apple2/video-apple2.hpp"

namespace {

using ember::logic::hardware::Apple2VideoMode;
using ember::logic::hardware::Apple2VideoSource;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::VideoApple2;
namespace hw = ember::contracts::hardware;

constexpr hw::MasterTime LINE_TICKS = 912;
constexpr hw::MasterTime STRETCH_TICKS = 2;

/** 显示来源：主存全是低分辨率颜色 1 的字节（上半块颜色 1）；高分辨率第 0 行最后一个字节可单独指定。 */
class FixedSource final : public Apple2VideoSource {
 public:
  Apple2VideoMode videoMode() const override { return mode; }
  std::uint8_t readVideoByte(std::uint16_t address) const override { return address == HIRES_ROW_0_LAST ? hiresLastByte : fill; }
  std::uint8_t readVideoAuxByte(std::uint16_t address) const override { return address == auxOverrideAddress ? auxOverrideValue : auxFill; }

  static constexpr std::uint16_t HIRES_ROW_0_LAST = 0x2027;

  Apple2VideoMode mode;
  std::uint8_t fill{0x01};
  std::uint8_t hiresLastByte{0x01};
  /** 辅存里的字节：除 auxOverrideAddress 这一个地址外都是 auxFill。 */
  std::uint8_t auxFill{0x00};
  std::uint16_t auxOverrideAddress{0xFFFF};
  std::uint8_t auxOverrideValue{0x00};
};

struct Rig {
  Rig() : video(scheduler, source, LINE_TICKS, STRETCH_TICKS) { video.reset(true); }

  std::uint32_t pixel(unsigned x, unsigned y) const {
    const std::span<const std::uint32_t> pixels = video.frame().pixels;
    return pixels[static_cast<std::size_t>(y) * VideoApple2::FRAME_WIDTH + x];
  }

  MasterScheduler scheduler;
  FixedSource source;
  VideoApple2 video;
};

TEST(VideoApple2Cycles, ModeSwitchMidLineSplitsTheLine) {
  Rig rig;
  rig.source.mode.text = true;
  // 第 0 行：第 25 个周期起画字节。先过 30 个周期（画了第 0 到 4 列的文本）。
  rig.scheduler.advance(30 * 14);
  rig.source.mode.text = false;  // 切到低分辨率
  rig.scheduler.advance(LINE_TICKS - 30 * 14);  // 这一行剩下的周期照低分辨率画
  // 完成一帧才有画面。
  rig.scheduler.advance(LINE_TICKS * (VideoApple2::SCANLINES_PER_FRAME - 1));
  ASSERT_EQ(rig.video.frameCount(), 1U);
  const std::uint32_t white = rig.pixel(0, 0);  // 字节 01 的字符第 0 行全是背景（白，反相）
  const std::vector<std::uint32_t> colors = VideoApple2::loresColors();
  // 第 0 列（周期 25 到 29 之间画的）是文本：反相字符 01 的行 0 全亮。
  EXPECT_EQ(white, colors[15]);
  // 第 10 列（x=70 起）是切换后画的低分辨率颜色 1。
  EXPECT_EQ(rig.pixel(70, 0), colors[1]);
  // 第 39 列也是低分辨率。
  EXPECT_EQ(rig.pixel(39 * 7 + 3, 0), colors[1]);
}

TEST(VideoApple2Cycles, LineTakes912TicksAndFrameTakes262Lines) {
  Rig rig;
  // 一行 65 个周期：64 个 14 拍加最后一个 16 拍。差 1 拍时还差一个周期。
  rig.scheduler.advance(LINE_TICKS - 1);
  EXPECT_EQ(rig.video.scanline(), 0) << "行末拉长周期还没结束";
  rig.scheduler.advance(1);
  EXPECT_EQ(rig.video.scanline(), 1);
  rig.scheduler.advance(LINE_TICKS * (VideoApple2::SCANLINES_PER_FRAME - 1));
  EXPECT_EQ(rig.video.frameCount(), 1U);
  EXPECT_EQ(rig.video.scanline(), 0);
  EXPECT_FALSE(rig.video.inVerticalBlank());
}

TEST(VideoApple2Cycles, HiresLastByteOfALineIsDrawn) {
  Rig rig;
  rig.source.mode.text = false;
  rig.source.mode.hires = true;
  rig.source.fill = 0x00;
  rig.source.hiresLastByte = 0x40;  // 第 39 列的第 6 个点，即最右边的点
  rig.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  ASSERT_GE(rig.video.frameCount(), 1U);
  const std::uint32_t black = rig.pixel(100, 0);
  EXPECT_NE(rig.pixel(558, 0), black) << "最右边的孤立亮点要画出来";
  EXPECT_EQ(rig.pixel(540, 0), black);
}

TEST(VideoApple2Cycles, CharacterRomSuppliesTheTextGlyphs) {
  // 字符发生器：显示字节 $81 与 $01 都选字模 1，第 0 行只亮最左的点（位 0）。
  std::array<std::uint8_t, 1024> rom{};
  rom[1 * 8] = 0x01;
  const std::vector<std::uint32_t> colors = VideoApple2::loresColors();
  const std::uint32_t white = colors[15];
  const std::uint32_t black = colors[0];

  Rig normal;
  normal.video.setCharacterRom(rom);
  normal.source.fill = 0x81;  // $80 以上正常显示
  normal.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  EXPECT_EQ(normal.pixel(0, 0), white) << "最左的点亮";
  EXPECT_EQ(normal.pixel(2, 0), black) << "第二个点不亮";

  Rig inverted;
  inverted.video.setCharacterRom(rom);
  inverted.source.fill = 0x01;  // $40 以下反相
  inverted.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  EXPECT_EQ(inverted.pixel(0, 0), black);
  EXPECT_EQ(inverted.pixel(2, 0), white);

  // 闪烁区（$40-$7F）取低 6 位选字模：$61 选字模 33（不是 $61 本身），第一帧是正常显示。
  std::array<std::uint8_t, 1024> flashRom{};
  flashRom[33 * 8] = 0x01;
  Rig flashing;
  flashing.video.setCharacterRom(flashRom);
  flashing.source.fill = 0x61;
  flashing.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  EXPECT_EQ(flashing.pixel(0, 0), white);
  EXPECT_EQ(flashing.pixel(2, 0), black);
}

TEST(VideoApple2Cycles, Text80PutsTheAuxCharacterOnTheLeftAndTheMainCharacterOnTheRight) {
  // 字模 1 的第 0 行只亮最左的点；字模 0 全空。
  std::array<std::uint8_t, 1024> rom{};
  rom[1 * 8] = 0x01;
  const std::vector<std::uint32_t> colors = VideoApple2::loresColors();
  Rig rig;
  rig.video.setCharacterRom(rom);
  rig.source.mode.column80 = true;
  rig.source.auxFill = 0x81;  // 辅存的字符：字模 1
  rig.source.fill = 0x80;     // 主存的字符：字模 0
  rig.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  ASSERT_GE(rig.video.frameCount(), 1U);
  EXPECT_EQ(rig.pixel(0, 0), colors[15]) << "辅存字符在左，每个点一个像素";
  EXPECT_EQ(rig.pixel(1, 0), colors[0]);
  EXPECT_EQ(rig.pixel(7, 0), colors[0]) << "主存字符在右，字模 0 是空的";
  rig.source.fill = 0x81;
  rig.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  EXPECT_EQ(rig.pixel(7, 0), colors[15]);
  EXPECT_EQ(rig.pixel(14, 0), colors[15]) << "第 1 列的辅存字符从 14 像素起";
}

TEST(VideoApple2Cycles, DoubleLoresShowsTheAuxNibbleOnTheLeftAndTheMainNibbleOnTheRight) {
  const std::vector<std::uint32_t> colors = VideoApple2::loresColors();
  Rig rig;
  rig.source.mode.text = false;
  rig.source.mode.column80 = true;
  rig.source.auxFill = 0x02;  // 上半块颜色 2
  rig.source.fill = 0x01;     // 上半块颜色 1
  rig.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  ASSERT_GE(rig.video.frameCount(), 1U);
  EXPECT_EQ(rig.pixel(0, 0), colors[2]);
  EXPECT_EQ(rig.pixel(6, 0), colors[2]);
  EXPECT_EQ(rig.pixel(7, 0), colors[1]);
  EXPECT_EQ(rig.pixel(13, 0), colors[1]);
}

TEST(VideoApple2Cycles, DoubleHiresTurnsFourBitsIntoOneColorAndMonochromeKeepsEveryBit) {
  const std::vector<std::uint32_t> colors = VideoApple2::loresColors();
  // 第 0 行第 0 列的辅存字节只有位 0 为 1：第一个色块的四位是 0001，循环左移一位后取低分辨率颜色 2。
  Rig color;
  color.source.mode.text = false;
  color.source.mode.hires = true;
  color.source.mode.column80 = true;
  color.source.mode.doubleHires = true;
  color.source.fill = 0x00;
  color.source.auxOverrideAddress = 0x2000;
  color.source.auxOverrideValue = 0x01;
  color.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  ASSERT_GE(color.video.frameCount(), 1U);
  EXPECT_EQ(color.pixel(0, 0), colors[2]);
  EXPECT_EQ(color.pixel(3, 0), colors[2]) << "一个色块 4 个像素宽";
  EXPECT_EQ(color.pixel(4, 0), colors[0]);

  Rig mono;
  mono.source.mode = color.source.mode;
  mono.source.mode.colorEnabled = false;
  mono.source.fill = 0x00;
  mono.source.auxOverrideAddress = 0x2000;
  mono.source.auxOverrideValue = 0x01;
  mono.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  EXPECT_EQ(mono.pixel(0, 0), colors[15]) << "单色时每位一个像素";
  EXPECT_EQ(mono.pixel(1, 0), colors[0]);
  EXPECT_EQ(mono.pixel(3, 0), colors[0]);
}

TEST(VideoApple2Cycles, FullCharacterGeneratorPicksTheSetByTheAlternateSwitchAndFlashesOnlyThePrimarySet) {
  // 主字符集的字符码 $41 只亮最左的点（位 0），备用字符集的只亮第二个点（位 1）；表里的闪烁字符字模已经是反相的。
  std::array<std::uint8_t, 2 * 256 * 8> glyphs{};
  glyphs[(0 * 256 + 0x41) * 8] = 0x01;
  glyphs[(1 * 256 + 0x41) * 8] = 0x02;
  const std::vector<std::uint32_t> colors = VideoApple2::loresColors();
  const std::uint32_t white = colors[15];
  const std::uint32_t black = colors[0];

  Rig primary;
  primary.video.setCharacterGenerator(glyphs);
  primary.source.fill = 0x41;
  primary.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  EXPECT_EQ(primary.pixel(0, 0), white) << "主字符集：最左的点亮";
  EXPECT_EQ(primary.pixel(2, 0), black);
  primary.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME * 16);
  EXPECT_EQ(primary.pixel(0, 0), black) << "闪烁周期里闪烁字符整个取反";
  EXPECT_EQ(primary.pixel(2, 0), white);

  Rig alternate;
  alternate.video.setCharacterGenerator(glyphs);
  alternate.source.mode.altCharset = true;
  alternate.source.fill = 0x41;
  alternate.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME * 17);
  EXPECT_EQ(alternate.pixel(0, 0), black) << "备用字符集：第二个点亮";
  EXPECT_EQ(alternate.pixel(2, 0), white) << "备用字符集不闪烁";
}

TEST(VideoApple2Cycles, LoresIsSingleWhenTheStrictDoubleLoresNeedsTheDoubleSwitchToo) {
  const std::vector<std::uint32_t> colors = VideoApple2::loresColors();
  Rig rig;
  rig.source.mode.text = false;
  rig.source.mode.column80 = true;
  rig.source.mode.strictDoubleLores = true;
  rig.source.auxFill = 0x02;
  rig.source.fill = 0x01;
  rig.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  EXPECT_EQ(rig.pixel(0, 0), colors[1]) << "双倍开关没开：按 40 列的单低分辨率画，不取辅存";
  EXPECT_EQ(rig.pixel(7, 0), colors[1]);
  rig.source.mode.doubleHires = true;
  rig.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  EXPECT_EQ(rig.pixel(0, 0), colors[2]) << "双倍开关打开：辅存的色块在左";
  EXPECT_EQ(rig.pixel(7, 0), colors[1]);
}

TEST(VideoApple2Cycles, BlankingAddressOffsetCanBeTurnedOff) {
  Rig withOffset;
  withOffset.scheduler.advance(14);  // 过了第 0 个周期：扫描器落在水平消隐期
  Rig withoutOffset;
  withoutOffset.video.setBlankingAddressOffset(false);
  withoutOffset.scheduler.advance(14);
  EXPECT_EQ(withOffset.video.floatingBusAddress() & 0x1000U, 0x1000U) << "苹果 II 的消隐期地址加 $1000";
  EXPECT_EQ(withoutOffset.video.floatingBusAddress() & 0x1000U, 0U);
}

TEST(VideoApple2Cycles, RenderNowEqualsCycleRenderingForStaticModes) {
  Rig rig;
  rig.source.mode.text = false;  // 静止的低分辨率画面
  rig.scheduler.advance(LINE_TICKS * VideoApple2::SCANLINES_PER_FRAME);
  const auto byCycleSpan = rig.video.frame().pixels;
  const std::vector<std::uint32_t> byCycle(byCycleSpan.begin(), byCycleSpan.end());
  rig.video.renderNow();
  const auto byNowSpan = rig.video.frame().pixels;
  const std::vector<std::uint32_t> byNow(byNowSpan.begin(), byNowSpan.end());
  EXPECT_EQ(byCycle, byNow) << "模式不变时逐周期渲染与整帧渲染一致";
}

}  // namespace