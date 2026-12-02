/*
 * ------------------------------------------------------------------------
 * 名称：dram-power-up.hpp
 * 说明：DRAM 上电内容的填充：真机的 DRAM 上电不归零，每个单元停在上电时的不定状态，
 *       同一台机器每次开机的图案大体相同；这里用固定种子的伪随机序列填充，
 *       画面呈现杂字符且每次开机可重复。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：苹果 II 类主板（apple2、cec1）共用；只在上电时用，软复位保持 RAM 内容。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <span>

namespace ember::bootstrap {

/**
 * 用伪随机字节填充一块 DRAM（上电内容）。
 * @param bytes 要填充的存储。
 * @param state 伪随机发生器的状态（非零种子）；填充后带出新状态，
 * 多块存储依次填充时传入上一次的返回值，各块的内容不同。
 * @return 填充后的发生器状态。
 */
inline std::uint32_t fillDramPowerUp(std::span<std::uint8_t> bytes, std::uint32_t state) {
  for (std::uint8_t& byte : bytes) {
    // xorshift32：每个字节取一次迭代结果的低 8 位。
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    byte = static_cast<std::uint8_t>(state);
  }
  return state;
}

}  // namespace ember::bootstrap