/*
 * ------------------------------------------------------------------------
 * 名称：ps2-protocol-test.cpp
 * 说明：PS/2 共用协议的测试：奇校验、一帧各位的电平、收到的帧解出字节、鼠标数据包的符号位与溢出位。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "shared/ps2/ps2-protocol.hpp"

namespace {

namespace ps2 = ember::shared::ps2;

/** 按 frameBit 把一个字节编成 11 位的帧。 */
std::uint16_t encode(std::uint8_t data) {
  std::uint16_t bits = 0;
  for (unsigned index = 0; index < ps2::FRAME_BITS; ++index) {
    if (ps2::frameBit(data, index)) bits = static_cast<std::uint16_t>(bits | (1U << index));
  }
  return bits;
}

TEST(Ps2Protocol, TheParityBitMakesTheOnesOdd) {
  EXPECT_TRUE(ps2::oddParityBit(0x00));
  EXPECT_FALSE(ps2::oddParityBit(0x01));
  EXPECT_TRUE(ps2::oddParityBit(0xFA)) << "$FA 有 6 个 1";
  EXPECT_FALSE(ps2::oddParityBit(0xEA)) << "$EA 有 5 个 1";
}

TEST(Ps2Protocol, AFrameIsStartDataLowBitFirstParityAndStop) {
  EXPECT_EQ(encode(0x01), 0b10'0000'0001'0U) << "起始 0，数据 1，校验 0，停止 1";
  EXPECT_EQ(encode(0xFA), 0b11'1111'1010'0U);
}

TEST(Ps2Protocol, AnEncodedFrameDecodesBackToItsByte) {
  for (unsigned value = 0; value < 256; ++value) {
    const auto data = static_cast<std::uint8_t>(value);
    EXPECT_EQ(ps2::decodeFrame(encode(data)), data) << value;
  }
}

TEST(Ps2Protocol, ABadStartParityOrStopBitIsRejected) {
  const std::uint16_t good = encode(0x5A);
  EXPECT_FALSE(ps2::decodeFrame(static_cast<std::uint16_t>(good | 0x001U)).has_value()) << "起始位为 1";
  EXPECT_FALSE(ps2::decodeFrame(static_cast<std::uint16_t>(good ^ 0x200U)).has_value()) << "校验位不对";
  EXPECT_FALSE(ps2::decodeFrame(static_cast<std::uint16_t>(good & ~0x400U)).has_value()) << "停止位为 0";
}

TEST(Ps2Protocol, AMovementPacketCarriesSignBitsAndOverflows) {
  EXPECT_EQ(ps2::movementPacket(0x08, 3, -2), (std::array<std::uint8_t, 3>{0x28, 0x03, 0xFE}));
  EXPECT_EQ(ps2::movementPacket(0x01, -300, 255), (std::array<std::uint8_t, 3>{0x51, 0x00, 0xFF}))
      << "第一个位移超出范围：符号位与溢出位都置上，按 0 发送";
  EXPECT_EQ(ps2::movementPacket(0x00, 0, 256), (std::array<std::uint8_t, 3>{0x80, 0x00, 0x00}));
}

}  /* namespace */
