/*
 * ------------------------------------------------------------------------
 * 名称：tms-synth.hpp
 * 说明：TMS5220 式的 LPC 合成：按芯片的整数运算把一帧帧参数合成成采样，供语音芯片的灵童变体使用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：做法依照 MAME 的 TMS5220 模型（BSD-3-Clause，见 core/third_party/mame-tms5220）：
 *       一帧 200 个采样分 8 个插值周期，每周期 25 个采样，
 *       参数在周期开始时按 3、3、3、2、2、1、1、0 的右移量
 *       向目标靠近；清浊音变化或由静音转出时只在最后一个周期跳到目标（插值被抑制）；
 *       浊音激励是 52 点的啁啾表，清音激励是 13 位伪随机数给出的正负 64；
 *       格型滤波器的乘法器把 K 回绕到 10 位、另一边回绕到 15 位，输出回绕后限在 -2048 到 2047。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>

#include "contracts/hardware/state-stream.hpp"

namespace ember::logic::hardware {

/** TMS5220 式的 LPC 合成器。 */
class TmsSynth final {
 public:
  /** LPC 的阶数。 */
  static constexpr unsigned ORDER = 10;
  /** 一帧的采样数与插值周期数。 */
  static constexpr unsigned SAMPLES_PER_FRAME = 200;
  static constexpr unsigned PERIODS_PER_FRAME = 8;
  /** 输出的满幅（限幅后的值乘 16）。 */
  static constexpr int FULL_SCALE = 2047 * 16;

  /** 一帧的目标参数，用芯片自己的单位（能量 0-114，音高 0-159，K 为 10 位有符号数）。 */
  struct Target {
    int energy{0};
    int pitch{0};
    std::array<int, ORDER> k{};
  };

  /** 回到上电状态：参数、滤波器与随机数清零，上一帧当作静音的清音帧。 */
  void reset();

  /** 开始合成一帧，目标是 target；之后调用 SAMPLES_PER_FRAME 次 sample()。 */
  void beginFrame(const Target& target);

  /** 合成下一个采样，范围约 -FULL_SCALE 到 FULL_SCALE。 */
  int sample();

  /** 存档：目标参数、当前参数、滤波器与随机数。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("TMSS"));
    out.i32(target_.energy);
    out.i32(target_.pitch);
    for (const int value : target_.k) out.i32(value);
    out.boolean(newSilence_);
    out.boolean(newUnvoiced_);
    out.boolean(oldSilence_);
    out.boolean(oldUnvoiced_);
    out.boolean(inhibit_);
    out.boolean(unvoiced_);
    out.i32(energy_);
    out.i32(pitch_);
    for (const int value : k_) out.i32(value);
    out.i32(previousEnergy_);
    out.i32(pitchCount_);
    out.u32(sampleIndex_);
    for (const int value : x_) out.i32(value);
    out.u16(random_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("TMSS"));
    target_.energy = in.i32();
    target_.pitch = in.i32();
    for (int& value : target_.k) value = in.i32();
    newSilence_ = in.boolean();
    newUnvoiced_ = in.boolean();
    oldSilence_ = in.boolean();
    oldUnvoiced_ = in.boolean();
    inhibit_ = in.boolean();
    unvoiced_ = in.boolean();
    energy_ = in.i32();
    pitch_ = in.i32();
    for (int& value : k_) value = in.i32();
    previousEnergy_ = in.i32();
    pitchCount_ = in.i32();
    sampleIndex_ = in.u32();
    if (pitchCount_ < 0) throw contracts::hardware::StateReader::corrupt("语音合成器的音高计数不能是负数");
    for (int& value : x_) value = in.i32();
    random_ = in.u16();
  }

 private:
  /** 插值周期开始：按右移量把当前参数向目标靠近。 */
  void stepParameters(unsigned period);
  /** 格型滤波器走一步，返回滤波器的输出（14 位）。 */
  int lattice(int excitation);
  /** 13 位伪随机数走一步（每个采样走 20 步）。 */
  void stepRandom();

  /** 这一帧的目标与它是不是静音帧、清音帧。 */
  Target target_{};
  bool newSilence_{true};
  bool newUnvoiced_{true};
  /** 上一帧是不是静音帧、清音帧。 */
  bool oldSilence_{true};
  bool oldUnvoiced_{true};
  /** 这一帧的插值被抑制。 */
  bool inhibit_{true};
  /** 这个插值周期用清音激励。 */
  bool unvoiced_{true};
  /** 当前的能量、音高与反射系数。 */
  int energy_{0};
  int pitch_{0};
  std::array<int, ORDER> k_{};
  /** 上一个采样的能量（激励按它放大）。 */
  int previousEnergy_{0};
  /** 音高计数（啁啾表的下标）。 */
  int pitchCount_{0};
  /** 帧内的采样序号。 */
  unsigned sampleIndex_{0};
  /** 格型滤波器的后向状态。 */
  std::array<int, ORDER> x_{};
  /** 清音激励的伪随机数。 */
  std::uint16_t random_{0x1FFF};
};

}  /* namespace ember::logic::hardware */
