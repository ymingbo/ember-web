/*
 * ------------------------------------------------------------------------
 * 名称：bitmap-text.hpp
 * 说明：位图文字显示电路（实现 MapperCircuit 契约）：
 *       打开位图模式后，背景图块的图案按“一格 16 字节、
 *       左右两列各取一半”的单色字模读取；不含存储。学习卡插件、裕兴与金字塔学习机的主板共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：位图模式的开关：卡带经写寄存器（任意地址，值不为 0 打开），整机主板经 setBitmapMode；
 *       背景取指的识别见 shared/video/background-fetch.hpp，精灵的读取不改写；
 *       位图模式下背景的两次图案读取改读同一个字节：图案地址的位 12 取名称表地址的位 9
 *       （屏幕上半 16 行用图案表 0，下半用图案表 1），位 3 取名称表地址的位 0
 *       （偶数列取每格的前 8 字节，奇数列取后 8 字节），其余位照旧，所以两个位平面得到同一个字节，
 *       每个像素只有颜色 0 与 3；改写只影响 PPU 的取指，不改变图案存储区里的内容；
 *       电路不挂总线，由使用者在 PPU 每次读显存之前先 onVideoAddress、再 remapVideoRead。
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

/** 位图文字显示电路。 */
class BitmapText final : public contracts::hardware::MapperCircuit {
 public:
  /** 上电：位图模式关闭，取指跟踪清空。 */
  void reset() override;

  /** 写入：值不为 0 打开位图模式，为 0 关闭。 */
  void writeRegister(std::uint16_t address, std::uint8_t value) override;

  /** 打开或关闭位图模式（整机主板按自己的寄存器给出）。 */
  void setBitmapMode(bool on) { bitmapMode_ = on; }

  /** 位图模式是否打开。 */
  [[nodiscard]] bool bitmapMode() const { return bitmapMode_; }

  /** PPU 取指：记住最近的名称表地址，并认出属性字节之后的两次背景图案读取。 */
  void onVideoAddress(std::uint16_t address) override { fetch_.observe(address); }

  /** 位图模式下要改写背景的图案读取。 */
  [[nodiscard]] bool remapsVideoRead() const override { return true; }

  /** 位图模式下，背景的图案表读取改读由名称表地址决定的字节；其他情况原样返回。 */
  [[nodiscard]] std::uint16_t remapVideoRead(std::uint16_t address) const override;

  /** 最近一次名称表字节的地址（背景图块的位置）。 */
  [[nodiscard]] std::uint16_t tileAddress() const { return fetch_.tileAddress(); }

  /** 没有页号：页大小为 0。 */
  [[nodiscard]] std::size_t bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const override;

  /** 没有页号：总是 0。 */
  [[nodiscard]] unsigned bank(contracts::hardware::BankSpace space, std::uint16_t address) const override;

  /** 内部状态：bitmap（位图模式是否打开）。 */
  [[nodiscard]] std::vector<contracts::hardware::CircuitStateField> state() const override;

  /** 存档：位图模式是否打开与背景取指的识别进度。 */
  void saveState(contracts::hardware::StateWriter& out) const override {
    out.section(contracts::hardware::stateTag("BMTX"));
    const shared::video::BackgroundFetch::Progress progress = fetch_.progress();
    out.boolean(bitmapMode_);
    out.u16(progress.tileAddress);
    out.u8(progress.pendingPatterns);
    out.boolean(progress.background);
  }

  void loadState(contracts::hardware::StateReader& in) override {
    in.section(contracts::hardware::stateTag("BMTX"));
    const bool bitmapMode = in.boolean();
    shared::video::BackgroundFetch::Progress progress{};
    progress.tileAddress = in.u16();
    progress.pendingPatterns = in.u8();
    progress.background = in.boolean();
    if (!fetch_.restore(progress)) throw contracts::hardware::StateReader::corrupt("背景取指的识别进度超出范围");
    bitmapMode_ = bitmapMode;
  }

 private:
  /** 位图模式是否打开。 */
  bool bitmapMode_{false};
  /** 背景取指的识别。 */
  shared::video::BackgroundFetch fetch_;
};

}  /* namespace ember::logic::hardware::mapper_chips */
