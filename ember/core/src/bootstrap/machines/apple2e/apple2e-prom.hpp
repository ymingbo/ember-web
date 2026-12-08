/*
 * ------------------------------------------------------------------------
 * 名称：apple2e-prom.hpp
 * 说明：苹果 IIe 槽 6 的 Disk II 接口卡引导 PROM 声明：16 扇区（DOS 3.3、ProDOS），CPU 地址 $C600-$C6FF。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：数据在 apple2e-prom.cpp，由 tools/dev/gen-apple2-prom.mjs 生成，不手改。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace ember::bootstrap::apple2e_prom {

/** 引导 PROM 的大小（字节）。 */
inline constexpr std::size_t PROM_SIZE = 256;

/** 16 扇区接口卡的引导程序：只能引导每道 16 个扇区的盘。 */
extern const std::array<std::uint8_t, PROM_SIZE> BOOT_16;

}  // namespace ember::bootstrap::apple2e_prom
