/*
 * ------------------------------------------------------------------------
 * 名称：phone-line.hpp
 * 说明：硬件契约：电话线，调制解调器与外部电话网之间的接口：摘挂机、8 kHz 的 16 位声音采样、振铃。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：采样按模拟时间收发：调制解调器每运行一段时间，送出与这段时间等长的采样，并取回同样多的采样（线路没有送到的部分按静音）；
 *       摘挂机附带它在声音流里的采样位置，脉冲拨号靠它还原断续的节拍；
 *       没有接电话局时用 NullPhoneLine：不可用，摘机听不到任何声音。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace ember::contracts::hardware {

/** 调制解调器的状态（设备面板显示）。 */
enum class ModemState : std::uint8_t { NoLine, OnHook, Dialing, Ringing, Handshaking, Connected };

/** 主机上调制解调器的状态。 */
struct ModemInfo {
  ModemState state{ModemState::NoLine};
  /** 连通时的速率（bps），其余时候为 0。 */
  unsigned rate{0};
  /** 最近拨的号码。 */
  std::string number;

  friend bool operator==(const ModemInfo&, const ModemInfo&) = default;
};

/** 电话线。 */
class PhoneLine {
 public:
  virtual ~PhoneLine() = default;

  /** 线路是否可用（已连到电话局并登记成功）。 */
  [[nodiscard]] virtual bool available() const = 0;

  /**
   * 摘机或挂机。
   * @param offHook true 为摘机。
   * @param position 这个动作在送出声音流里的采样位置（从摘机后第一个采样算起的累计个数）。
   */
  virtual void setHook(bool offHook, std::uint64_t position) = 0;

  /** 送出采样（8 kHz，16 位）。 */
  virtual void write(std::span<const std::int16_t> samples) = 0;

  /**
   * 取已经到达的采样。
   * @return 取到的个数；不足的部分由调用者按静音处理。
   */
  virtual std::size_t read(std::span<std::int16_t> out) = 0;

  /** 最近一次 read 取到的采样是否欠载重复块（交换机在一方静默时重复上一块维持载波）；是时调用者丢弃这段解调出的字节。 */
  [[nodiscard]] virtual bool lastReadRepeated() const { return false; }

  /** 电话局是否正在对本线振铃（振铃信号有效的这一刻）。 */
  [[nodiscard]] virtual bool ringing() const = 0;
};

/** 没有电话线：不可用，不送也不收。 */
class NullPhoneLine final : public PhoneLine {
 public:
  [[nodiscard]] bool available() const override { return false; }
  void setHook(bool /*offHook*/, std::uint64_t /*position*/) override {}
  void write(std::span<const std::int16_t> /*samples*/) override {}
  std::size_t read(std::span<std::int16_t> /*out*/) override { return 0; }
  [[nodiscard]] bool ringing() const override { return false; }
};

}  // namespace ember::contracts::hardware
