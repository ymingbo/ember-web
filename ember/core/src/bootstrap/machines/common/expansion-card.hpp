/*
 * ------------------------------------------------------------------------
 * 名称：expansion-card.hpp
 * 说明：苹果类扩展槽（苹果 II 类机型与中华学习机的 50 针槽）里的扩展卡的公共接口。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-13
 * 备注：卡插在哪个槽由构造时的槽号决定，卡按槽号译码：
 *       设备选择区 $C0n0-$C0nF（n 为 8 加槽号）、槽 ROM 区 $Cn00-$CnFF、
 *       以及 $D000-$FFFF 的读写窗口（汉卡一类的内存卡用）；
 *       主板按地址找到槽里的卡再调用这些函数，空槽没有响应。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "contracts/hardware/state-stream.hpp"

namespace ember::bootstrap {

/** 苹果类扩展卡。 */
class ExpansionCard {
 public:
  /** @param slot 槽号，从 1 起。 */
  explicit ExpansionCard(unsigned slot) : slot_(slot) {}
  virtual ~ExpansionCard() = default;

  ExpansionCard(const ExpansionCard&) = delete;
  ExpansionCard& operator=(const ExpansionCard&) = delete;

  /** 卡的标识，与 contracts/hardware/slot-cards.hpp 里的 CARD_* 一致。 */
  [[nodiscard]] virtual std::string_view id() const = 0;

  /** 卡插着的槽号。 */
  [[nodiscard]] unsigned slot() const { return slot_; }

  /** 上电；默认等同复位。 */
  virtual void powerOn() { reset(); }

  /** 复位。 */
  virtual void reset() {}

  /**
   * 读设备选择区 $C0n0-$C0nF，读可以有副作用。
   * @param low 地址的低 4 位。
   * @return 卡驱动的数据；卡不驱动数据线时为空。
   */
  virtual std::optional<std::uint8_t> readDevice(std::uint8_t low) {
    static_cast<void>(low);
    return std::nullopt;
  }

  /** 写设备选择区。 */
  virtual void writeDevice(std::uint8_t low, std::uint8_t value) {
    static_cast<void>(low);
    static_cast<void>(value);
  }

  /**
   * 读槽 ROM 区 $Cn00-$CnFF。
   * @param offset 地址的低 8 位。
   * @return 卡驱动的数据；卡没有 ROM 或不驱动这个地址时为空。
   */
  [[nodiscard]] virtual std::optional<std::uint8_t> readSlotRom(std::uint8_t offset) const {
    static_cast<void>(offset);
    return std::nullopt;
  }

  /** 写槽 ROM 区。 */
  virtual void writeSlotRom(std::uint8_t offset, std::uint8_t value) {
    static_cast<void>(offset);
    static_cast<void>(value);
  }

  /** 卡是否正在驱动 $D000-$FFFF 的读（优先于主板的语言卡与系统 ROM）。 */
  [[nodiscard]] virtual bool drivesHighRead() const { return false; }

  /** 卡驱动 $D000-$FFFF 时这个地址读到的字节。 */
  [[nodiscard]] virtual std::uint8_t readHigh(std::uint16_t address) const {
    static_cast<void>(address);
    return 0;
  }

  /** 卡是否接收 $D000-$FFFF 的写。 */
  [[nodiscard]] virtual bool writesHigh() const { return false; }

  /** 写 $D000-$FFFF。 */
  virtual void writeHigh(std::uint16_t address, std::uint8_t value) {
    static_cast<void>(address);
    static_cast<void>(value);
  }

  /** 存档。 */
  virtual void saveState(contracts::hardware::StateWriter& out) const { static_cast<void>(out); }

  /** 读档。 */
  virtual void loadState(contracts::hardware::StateReader& in) { static_cast<void>(in); }

  /** 卡上可读写的存储，调试读写用；没有时为空。 */
  [[nodiscard]] virtual std::span<std::uint8_t> ram() { return {}; }

  /** 卡上只读的存储（引导 PROM 等），调试读用；没有时为空。 */
  [[nodiscard]] virtual std::span<const std::uint8_t> rom() const { return {}; }

 protected:
  unsigned slot_;
};

}  // namespace ember::bootstrap
