/*
 * ------------------------------------------------------------------------
 * 名称：read-patch.hpp
 * 说明：硬件契约：CPU 总线的读补丁：读到某个地址时把设备给出的值换成补丁的值，
 *       用来实现 Game Genie 这类改读 ROM 的金手指。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：补丁只影响 CPU 总线上的读（含取指），不改设备里的内容，调试读（peek）也不受影响。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>

namespace ember::contracts::hardware {

/** 一个读补丁。 */
struct ReadPatch {
  /** 总线地址。 */
  std::uint16_t address{0};
  /** 读到这个地址时换成的值。 */
  std::uint8_t value{0};
  /** 有值时，只有设备本来给出的值等于它才替换（Game Genie 八位码的比较值）。 */
  std::optional<std::uint8_t> compare;
};

}  // namespace ember::contracts::hardware
