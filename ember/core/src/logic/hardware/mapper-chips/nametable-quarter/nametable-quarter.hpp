/*
 * ------------------------------------------------------------------------
 * 名称：nametable-quarter.hpp
 * 说明：按名称表分四带读图案的显示电路（实现 MapperCircuit 契约）：
 *       位图模式下，背景图块的图案取自图案 RAM 里与所在带对应的 4K 单元；不含存储。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：写寄存器（任意地址）：值不为 0 打开位图模式，为 0 关闭；
 *       带号取最近一次名称表（不含属性字节）
 *       地址的位 9-8（见 shared/video/background-fetch.hpp 的 nametableBand），
 *       也就是屏幕上每 8 行图块为一带，每带有自己的 256 个图块；
 *       位图模式下背景的两次图案读取改读图案 RAM：
 *       图案地址的位 12 选两个 16K 半区之一（位 12 为 1 取后半区），
 *       再按带号选半区里的 4K 单元，其余位照旧；
 *       背景取指的识别见 shared/video/background-fetch.hpp；精灵的读取不改写，按窗口译码读取；
 *       图案 RAM 是清单里电路接线 patternRam 指定的存储区；电路不挂总线，
 *       由使用它的卡带在 PPU 每次读图案表时先 onVideoAddress、再 readVideo。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "contracts/hardware/mapper-circuit.hpp"
#include "shared/video/background-fetch.hpp"

namespace ember::logic::hardware::mapper_chips {

/** 按名称表分四带读图案的显示电路。 */
class NametableQuarter final : public contracts::hardware::MapperCircuit {
 public:
  /** 上电：位图模式关闭，取指跟踪清空。 */
  void reset() override;

  /** 写入：值不为 0 打开位图模式，为 0 关闭。 */
  void writeRegister(std::uint16_t address, std::uint8_t value) override;

  /** PPU 取指：记住最近的名称表地址，并认出属性字节之后的两次背景图案读取。 */
  void onVideoAddress(std::uint16_t address) override { fetch_.observe(address); }

  [[nodiscard]] bool readsVideo() const override { return true; }

  /** 位图模式下背景的图案读取取自图案 RAM 里当前带的单元；其他情况返回空。 */
  [[nodiscard]] std::optional<std::uint8_t> readVideo(std::uint16_t address, const contracts::hardware::VideoSource& source) const override;

  /** 没有页号。 */
  [[nodiscard]] std::size_t bankSize(contracts::hardware::BankSpace space, std::uint16_t address) const override;
  [[nodiscard]] unsigned bank(contracts::hardware::BankSpace space, std::uint16_t address) const override;

  /** 内部状态：bitmap（位图模式是否打开）、band（当前带号）。 */
  [[nodiscard]] std::vector<contracts::hardware::CircuitStateField> state() const override;

  /** 存档：位图模式是否打开与背景取指的识别进度。 */
  void saveState(contracts::hardware::StateWriter& out) const override {
    out.section(contracts::hardware::stateTag("NTQT"));
    const shared::video::BackgroundFetch::Progress progress = fetch_.progress();
    out.boolean(bitmapMode_);
    out.u16(progress.tileAddress);
    out.u8(progress.pendingPatterns);
    out.boolean(progress.background);
  }

  void loadState(contracts::hardware::StateReader& in) override {
    in.section(contracts::hardware::stateTag("NTQT"));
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
