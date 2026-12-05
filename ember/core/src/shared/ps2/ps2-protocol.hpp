/*
 * ------------------------------------------------------------------------
 * 名称：ps2-protocol.hpp
 * 说明：PS/2 键盘与鼠标共用的协议：一帧 11 位的编排与解出、奇校验、常用的命令与应答字节、
 *       鼠标三字节数据包的组装。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：一帧的位按发送的先后编号：第 0 位是起始位（0），第 1 到 8 位是数据（低位在先），
 *       第 9 位是奇校验位（数据与它合起来有奇数个 1），第 10 位是停止位（1）；
 *       线的时序（谁给时钟、在哪个沿采样）随接法不同，由各个设备自己处理。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace ember::shared::ps2 {

/** 一帧的位数。 */
inline constexpr unsigned FRAME_BITS = 11;
/** 起始位、校验位、停止位在帧里的位号。 */
inline constexpr unsigned START_BIT = 0;
inline constexpr unsigned PARITY_BIT = 9;
inline constexpr unsigned STOP_BIT = 10;

/** 设备对命令的应答。 */
inline constexpr std::uint8_t ACKNOWLEDGE = 0xFA;
/** 设备复位后自检通过。 */
inline constexpr std::uint8_t SELF_TEST_PASSED = 0xAA;
/** 命令：复位。 */
inline constexpr std::uint8_t COMMAND_RESET = 0xFF;
/** 命令：读设备号。 */
inline constexpr std::uint8_t COMMAND_GET_DEVICE_ID = 0xF2;
/** 鼠标命令：读一个数据包。 */
inline constexpr std::uint8_t COMMAND_READ_DATA = 0xEB;

/** 鼠标数据包第 1 个字节的标志位：第 2、3 个字节各自的符号位与溢出位。 */
inline constexpr std::uint8_t PACKET_FIRST_NEGATIVE = 0x10;
inline constexpr std::uint8_t PACKET_SECOND_NEGATIVE = 0x20;
inline constexpr std::uint8_t PACKET_FIRST_OVERFLOW = 0x40;
inline constexpr std::uint8_t PACKET_SECOND_OVERFLOW = 0x80;
/** 数据包里一个位移能表示的范围（连同符号位共 9 位）。 */
inline constexpr int PACKET_DELTA_MIN = -256;
inline constexpr int PACKET_DELTA_MAX = 255;

/**
 * 数据的奇校验位。
 *
 * @param data 数据字节。
 * @return 数据里 1 的个数为偶数时为 true（校验位为 1）。
 */
constexpr bool oddParityBit(std::uint8_t data) {
  unsigned ones = 0;
  for (unsigned bit = 0; bit < 8; ++bit) ones += (data >> bit) & 1U;
  return (ones & 1U) == 0;
}

/**
 * 发送 data 时一帧里第 index 位的电平。
 *
 * @param data 数据字节。
 * @param index 位号，0 到 10。
 * @return 该位为 1 时为 true；index 超出时按空闲（1）。
 */
constexpr bool frameBit(std::uint8_t data, unsigned index) {
  if (index == START_BIT) return false;
  if (index < PARITY_BIT) return ((data >> (index - 1)) & 1U) != 0;
  if (index == PARITY_BIT) return oddParityBit(data);
  return true;
}

/**
 * 从收到的一帧里解出数据字节。
 *
 * @param bits 收到的 11 位，位 n 是帧的第 n 位。
 * @return 起始位为 0、校验对、停止位为 1 时返回数据字节，否则返回空。
 */
constexpr std::optional<std::uint8_t> decodeFrame(std::uint16_t bits) {
  const auto data = static_cast<std::uint8_t>(bits >> 1);
  const bool start = ((bits >> START_BIT) & 1U) != 0;
  const bool parity = ((bits >> PARITY_BIT) & 1U) != 0;
  const bool stop = ((bits >> STOP_BIT) & 1U) != 0;
  if (start || !stop || parity != oddParityBit(data)) return std::nullopt;
  return data;
}

/**
 * 组装鼠标的三字节数据包：第 1 个字节是按键位加两个位移的符号位与溢出位，
 * 后两个字节是两个位移的低 8 位。
 * 位移超出 -256 到 255 时置溢出位，该位移按 0 发送（符号位仍按原值）。
 *
 * @param flags 第 1 个字节里由设备决定的位（按键位与恒为 1 的位）。
 * @param first 第 2 个字节的位移。
 * @param second 第 3 个字节的位移。
 * @return 三个字节。
 */
constexpr std::array<std::uint8_t, 3> movementPacket(std::uint8_t flags, int first, int second) {
  std::uint8_t head = flags;
  if (first < 0) head = static_cast<std::uint8_t>(head | PACKET_FIRST_NEGATIVE);
  if (second < 0) head = static_cast<std::uint8_t>(head | PACKET_SECOND_NEGATIVE);
  if (first < PACKET_DELTA_MIN || first > PACKET_DELTA_MAX) {
    head = static_cast<std::uint8_t>(head | PACKET_FIRST_OVERFLOW);
    first = 0;
  }
  if (second < PACKET_DELTA_MIN || second > PACKET_DELTA_MAX) {
    head = static_cast<std::uint8_t>(head | PACKET_SECOND_OVERFLOW);
    second = 0;
  }
  return {head, static_cast<std::uint8_t>(first), static_cast<std::uint8_t>(second)};
}

}  /* namespace ember::shared::ps2 */
