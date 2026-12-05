/*
 * ------------------------------------------------------------------------
 * 名称：background-fetch-test.cpp
 * 说明：背景取指识别的测试：属性字节之后的两次图案表读取是背景的、精灵的读取不是、
 *       最近一次名称表字节的地址不被属性字节改变、带号与图块号字节的判断。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：按 PPU 的取指顺序喂地址：名称表字节、属性字节、图案低位平面、图案高位平面；
 *       精灵的取指只有图案表读取。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include "shared/video/background-fetch.hpp"

namespace {

using ember::shared::video::BackgroundFetch;
using ember::shared::video::isTileAddress;
using ember::shared::video::nametableBand;

TEST(BackgroundFetch, OnlyTheTwoPatternReadsAfterAnAttributeByteAreBackground) {
  BackgroundFetch fetch;
  fetch.observe(0x2021);
  fetch.observe(0x23C0);
  fetch.observe(0x0120);
  EXPECT_TRUE(fetch.background());
  fetch.observe(0x0128);
  EXPECT_TRUE(fetch.background());
  fetch.observe(0x0130);
  EXPECT_FALSE(fetch.background()) << "两次之后的图案读取不是背景的";
}

TEST(BackgroundFetch, PatternReadsWithoutAnAttributeByteBeforeThemAreNotBackground) {
  BackgroundFetch fetch;
  fetch.observe(0x2221);
  fetch.observe(0x0130);
  EXPECT_FALSE(fetch.background()) << "精灵的图案读取之前没有属性字节";
}

TEST(BackgroundFetch, TheTileAddressIsTheLatestNametableByteAndNotTheAttributeByte) {
  BackgroundFetch fetch;
  fetch.observe(0x2345);
  fetch.observe(0x23C5);
  EXPECT_EQ(fetch.tileAddress(), 0x2345);
  fetch.reset();
  EXPECT_EQ(fetch.tileAddress(), 0);
}

TEST(BackgroundFetch, TheBandIsBitsNineAndEightOfTheNametableAddress) {
  EXPECT_EQ(nametableBand(0x2000), 0);
  EXPECT_EQ(nametableBand(0x2100), 1);
  EXPECT_EQ(nametableBand(0x2A00), 2);
  EXPECT_EQ(nametableBand(0x2FBF), 3);
}

TEST(BackgroundFetch, TileAddressesAreNametableBytesBelowTheAttributeTable) {
  EXPECT_TRUE(isTileAddress(0x2000));
  EXPECT_TRUE(isTileAddress(0x2FBF));
  EXPECT_FALSE(isTileAddress(0x23C0)) << "属性字节";
  EXPECT_FALSE(isTileAddress(0x1FFF)) << "图案表";
  EXPECT_FALSE(isTileAddress(0x3000)) << "名称表的镜像不算";
}

}  /* namespace */
