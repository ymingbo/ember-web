/*
 * ------------------------------------------------------------------------
 * 名称：tms-synth.cpp
 * 说明：TMS5220 式 LPC 合成的实现，见 tms-synth.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/speech-lpc/tms-synth.hpp"

#include <algorithm>
#include <cstddef>

namespace ember::logic::hardware {

namespace {

/** 每个插值周期的采样数。 */
constexpr unsigned PERIOD_SAMPLES = TmsSynth::SAMPLES_PER_FRAME / TmsSynth::PERIODS_PER_FRAME;
/** 插值周期序号（0 是一帧的最后一个周期）对应的右移量；0 表示直接到达目标。 */
constexpr std::array<unsigned, TmsSynth::PERIODS_PER_FRAME> INTERPOLATION_SHIFT = {0, 3, 3, 3, 2, 2, 1, 1};
/** 浊音激励：啁啾表，下标超过 51 时取第 51 项。 */
constexpr std::array<std::int8_t, 52> CHIRP = {
    0x00, 0x03, 0x0F, 0x28, 0x4C, 0x6C, 0x71, 0x50, 0x25, 0x26, 0x4C, 0x44, 0x1A, 0x32, 0x3B, 0x13, 0x37, 0x1A,
    0x25, 0x1F, 0x1D, 0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,
    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0};
/** 清音激励的幅度。 */
constexpr int UNVOICED_EXCITATION = 64;
/** 由抑制插值转入最后一个周期时，音高计数清零的采样数。 */
constexpr unsigned PITCH_ZERO_SAMPLES = 2;
/** 每个采样伪随机数走的步数。 */
constexpr unsigned RANDOM_STEPS = 20;
constexpr std::uint16_t RANDOM_MASK = 0x1FFF;
/** 音高计数器是 9 位的。 */
constexpr int PITCH_COUNT_MASK = 0x1FF;
/** 乘法器两个输入回绕的范围：K 为 10 位，另一边 15 位；乘积右移 9 位。 */
constexpr int K_RANGE = 1024;
constexpr int SAMPLE_RANGE = 32768;
constexpr unsigned PRODUCT_SHIFT = 9;
/** 激励送进乘法器前左移的位数。 */
constexpr unsigned EXCITATION_SHIFT = 6;
/** 输出限幅与放大到满幅的倍数。 */
constexpr int OUTPUT_LIMIT = 2047;
constexpr int OUTPUT_GAIN = 16;

/** 把 value 回绕到 range 位宽的有符号数。 */
int wrap(int value, int range) {
  const int half = range / 2;
  while (value >= half) value -= range;
  while (value < -half) value += range;
  return value;
}

/** 芯片的乘法器：K 回绕到 10 位、另一边回绕到 15 位，乘积右移 9 位。 */
int multiply(int k, int value) { return (wrap(k, K_RANGE) * wrap(value, SAMPLE_RANGE)) >> PRODUCT_SHIFT; }

}  /* namespace */

void TmsSynth::reset() {
  target_ = Target{};
  newSilence_ = true;
  newUnvoiced_ = true;
  oldSilence_ = true;
  oldUnvoiced_ = true;
  inhibit_ = true;
  unvoiced_ = true;
  energy_ = 0;
  pitch_ = 0;
  k_.fill(0);
  previousEnergy_ = 0;
  pitchCount_ = 0;
  sampleIndex_ = 0;
  x_.fill(0);
  random_ = RANDOM_MASK;
}

/* 清浊音变化、由静音转出、由清音转入静音时，插值被抑制。 */
void TmsSynth::beginFrame(const Target& target) {
  target_ = target;
  newSilence_ = target.energy == 0;
  newUnvoiced_ = target.pitch == 0;
  inhibit_ = oldUnvoiced_ != newUnvoiced_ || (oldSilence_ && !newSilence_) || (oldUnvoiced_ && newSilence_);
  sampleIndex_ = 0;
}

/* period 为 1 到 8，第 8 个周期的序号按 0 算。 */
void TmsSynth::stepParameters(unsigned period) {
  const unsigned index = period % PERIODS_PER_FRAME;
  const bool hold = inhibit_ && index != 0;
  const unsigned shift = INTERPOLATION_SHIFT[index];
  if (!hold) {
    energy_ += (target_.energy - energy_) >> shift;
    pitch_ += (target_.pitch - pitch_) >> shift;
    for (std::size_t i = 0; i < ORDER; ++i) k_[i] += (target_.k[i] - k_[i]) >> shift;
  }
  /* 清音帧的 K5-K10 为 0。 */
  if (newUnvoiced_) std::fill(k_.begin() + 4, k_.end(), 0);
  /* 清浊音标志在最后一个周期才换成这一帧的。 */
  unvoiced_ = index == 0 ? newUnvoiced_ : oldUnvoiced_;
}

/* 格型滤波器：激励按上一采样的能量放大，自上而下算出前向值，再更新后向状态。 */
int TmsSynth::lattice(int excitation) {
  std::array<int, ORDER + 1> u{};
  u[ORDER] = multiply(previousEnergy_, excitation << EXCITATION_SHIFT);
  for (std::size_t i = ORDER; i-- > 0;) u[i] = u[i + 1] - multiply(k_[i], x_[i]);
  for (std::size_t i = ORDER - 1; i >= 1; --i) x_[i] = x_[i - 1] + multiply(k_[i - 1], u[i - 1]);
  x_[0] = u[0];
  previousEnergy_ = energy_;
  return u[0];
}

/* 抽头是位 12、3、2、0 的异或。 */
void TmsSynth::stepRandom() {
  for (unsigned step = 0; step < RANDOM_STEPS; ++step) {
    const unsigned bit = ((random_ >> 12) ^ (random_ >> 3) ^ (random_ >> 2) ^ random_) & 1U;
    random_ = static_cast<std::uint16_t>(((random_ << 1) | bit) & RANDOM_MASK);
  }
}

/* 激励先按这一采样的随机数或音高计数取，再走滤波器、随机数与音高计数。 */
int TmsSynth::sample() {
  if (sampleIndex_ % PERIOD_SAMPLES == 0) stepParameters(sampleIndex_ / PERIOD_SAMPLES + 1);
  int excitation = 0;
  if (unvoiced_) excitation = (random_ & 1U) != 0 ? -UNVOICED_EXCITATION : UNVOICED_EXCITATION;
  else excitation = CHIRP[static_cast<std::size_t>(std::min(pitchCount_, static_cast<int>(CHIRP.size()) - 1))];
  stepRandom();
  const int output = std::clamp(wrap(lattice(excitation), SAMPLE_RANGE), -OUTPUT_LIMIT - 1, OUTPUT_LIMIT);

  const bool lastPeriod = sampleIndex_ >= SAMPLES_PER_FRAME - PERIOD_SAMPLES;
  const bool pitchZero = inhibit_ && lastPeriod && sampleIndex_ < SAMPLES_PER_FRAME - PERIOD_SAMPLES + PITCH_ZERO_SAMPLES;
  ++pitchCount_;
  if (pitchCount_ >= pitch_ || pitchZero) pitchCount_ = 0;
  pitchCount_ &= PITCH_COUNT_MASK;

  if (++sampleIndex_ == SAMPLES_PER_FRAME) {
    oldSilence_ = newSilence_;
    oldUnvoiced_ = newUnvoiced_;
  }
  return output * OUTPUT_GAIN;
}

}  /* namespace ember::logic::hardware */
