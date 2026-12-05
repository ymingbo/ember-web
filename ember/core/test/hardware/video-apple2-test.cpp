/*
 * ------------------------------------------------------------------------
 * 名称：video-apple2-test.cpp
 * 说明：苹果 II 类视频生成器周期级渲染的测试：同一行内切换文本与低分辨率各自生效、
 *       每行 65 个周期（含行末拉长周期）与每帧 262 行的节拍、高分辨率每行最后一个字节的显示、
 *       接上字符发生器 ROM 后文本字模的取法。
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

  static constexpr std::uint16_t HIRES_ROW_0_LAST = 0x2027;

  Apple2VideoMode mode;
  std::uint8_t fill{0x01};
  std::uint8_t hiresLastByte{0x01};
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