/*
 * ------------------------------------------------------------------------
 * 名称：nametable-pattern.hpp
 * 说明：“背景图案表跟随名称表”电路（实现 MapperCircuit 契约）：背景图块取图案时，
 *       按这个图块所在的名称表决定读图案表 0（$0000 起）还是图案表 1（$1000 起）；不含存储。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：写寄存器（任意地址）：位 n（0 到 3）
 *       为 1 表示取自名称表 n 的背景图块读图案表 1，其他读图案表 $2000 位 4 选的那张；
 *       背景取指的识别见 shared/video/background-fetch.hpp（含 CPU 经 $2007 访问时的边界），
 *       精灵的读取不改写；
 *       sb97 主板与学习卡插件共用；电路不挂总线，
 *       由使用它的卡带在 PPU 每次读图案表之前先 onVideoAddress、再 remapVideoRead。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "contracts/hardware/mapper-circuit.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "shared/video/background-fetch.hpp"

namespace ember::logic::hardware::mapper_chips {

/** 背景图案表跟随名称表的电路。 */
class NametablePattern final : public contracts::hardware::MapperCircuit {
 public:
  /** 上电：没有名称表读图案表 1，取指跟踪清空。 */
  void reset() override;

  /** 写入：位 0 到 3 是各名称表的“读图案表 1”开关。 */
  void writeRegister(std::uint16_t address, std::uint8_t value) override;

  /** PPU 取指：记住最近的名称表地址，并认出属性字节之后的两次背景图案读取。 */
  void onVideoAddress(std::uint16_t address) override { fetch_.observe(address); }

  [[nodiscard]] bool remapsVideoRead() const override { return true; }

  /** 背景的图案表读取按开关把位 12 置 1；其他情况原样返回。 */
  [[nodiscard]] std::uint16_t remapVideoRead(std::uint16_t address) const override;

  /** 没有页号。 */
  [[nodiscard]] std::size_t bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const override;
  [[nodiscard]] unsigned bank(contracts::hardware::BankSpace space, std::uint16_t address) const override;

  /** 内部状态：mask（各名称表的开关）。 */
  [[nodiscard]] std::vector<contracts::hardware::CircuitStateField> state() const override;

  /** 存档：各名称表的开关与背景取指的识别进度。 */
  void saveState(contracts::hardware::StateWriter& out) const override {
    out.section(contracts::hardware::stateTag("NTPT"));
    const shared::video::BackgroundFetch::Progress progress = fetch_.progress();
    out.u8(mask_);
    out.u16(progress.tileAddress);
    out.u8(progress.pendingPatterns);
    out.boolean(progress.background);
  }

  void loadState(contracts::hardware::StateReader& in) override {
    in.section(contracts::hardware::stateTag("NTPT"));
    const std::uint8_t mask = in.u8();
    shared::video::BackgroundFetch::Progress progress{};
    progress.tileAddress = in.u16();
    progress.pendingPatterns = in.u8();
    progress.background = in.boolean();
    if (!fetch_.restore(progress)) throw contracts::hardware::StateReader::corrupt("背景取指的识别进度超出范围");
    mask_ = mask;
  }

 private:
  /** 各名称表的“读图案表 1”开关，位 n 对应名称表 n。 */
  std::uint8_t mask_{0};
  /** 背景取指的识别。 */
  shared::video::BackgroundFetch fetch_;
};

}  /* namespace ember::logic::hardware::mapper_chips */
