/*
 * ------------------------------------------------------------------------
 * 名称：nametable-band.hpp
 * 说明：分带显示电路（实现 MapperCircuit 契约）：
 *       屏幕分成四条，每条用自己的 4K 图案页作图案表 1；不含存储。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：写寄存器（任意地址）：值不为 0 打开分带，为 0 关闭；
 *       分带时当前带是总线上最近一次名称表（不含属性字节）
 *       地址的位 9-8（见 shared/video/background-fetch.hpp）：
 *       图块自己的取指逐行改变它，软件把 $2006 指到名称表某一行再上传图案时也改变它；
 *       图案页号（单位 4K）：分带时是“带号 × 2 + 1”，关闭时是 1，
 *       由卡带按接线设置到图案表 1 的窗口；带号变化时经 takeBankChange 通知卡带重新设置窗口。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "contracts/hardware/mapper-circuit.hpp"
#include "shared/video/background-fetch.hpp"

namespace ember::logic::hardware::mapper_chips {

/** 分带显示电路。 */
class NametableBand final : public contracts::hardware::MapperCircuit {
 public:
  /** 上电：分带关闭，带号为 0。 */
  void reset() override;

  /** 写入：值不为 0 打开分带，为 0 关闭。 */
  void writeRegister(std::uint16_t address, std::uint8_t value) override;

  /** PPU 取指：分带时记住最近一次名称表地址所在的带。 */
  void onVideoAddress(std::uint16_t address) override;

  /** 带号变化过时返回 true 并清除标志。 */
  bool takeBankChange() override;

  /** 页大小：4K。 */
  [[nodiscard]] std::size_t bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const override;

  /** 图案页号：分带时“带号 × 2 + 1”，关闭时 1；程序页没有页号。 */
  [[nodiscard]] unsigned bank(contracts::hardware::BankSpace space, std::uint16_t address) const override;

  /** 内部状态：banded（分带是否打开）、band（当前带号）。 */
  [[nodiscard]] std::vector<contracts::hardware::CircuitStateField> state() const override;

  /** 存档：分带是否打开、当前带号与带号变化的待取标志。 */
  void saveState(contracts::hardware::StateWriter& out) const override {
    out.section(contracts::hardware::stateTag("NTBD"));
    out.boolean(banded_);
    out.u8(band_);
    out.boolean(changed_);
  }

  void loadState(contracts::hardware::StateReader& in) override {
    in.section(contracts::hardware::stateTag("NTBD"));
    const bool banded = in.boolean();
    const std::uint8_t band = in.u8();
    const bool changed = in.boolean();
    if (band > 3) throw contracts::hardware::StateReader::corrupt("分带电路的带号超出范围");
    banded_ = banded;
    band_ = band;
    changed_ = changed;
  }

 private:
  /** 分带是否打开。 */
  bool banded_{false};
  /** 当前带号（0 到 3）。 */
  std::uint8_t band_{0};
  /** 带号变化过，还没经 takeBankChange 取走。 */
  bool changed_{false};
};

}  /* namespace ember::logic::hardware::mapper_chips */
