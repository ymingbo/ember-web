/*
 * ------------------------------------------------------------------------
 * 名称：speed-resampler.cpp
 * 说明：调速时的声音重采样的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/runtime/speed-resampler.hpp"

#include <algorithm>

namespace ember::logic::runtime {

namespace {

/** 浮点累加的误差容限，长度差不到它就算凑够了一个输出采样。 */
constexpr double LENGTH_EPSILON = 1e-9;

}  // namespace

void SpeedResampler::reset() {
  sum_ = 0.0;
  length_ = 0.0;
}

void SpeedResampler::process(std::span<const float> input, unsigned percent, std::vector<float>& output) {
  output.clear();
  if (percent == 0) return;
  /* 一个输出采样占的输入长度。 */
  const double span = static_cast<double>(percent) / 100.0;
  for (const float sample : input) {
    double remaining = 1.0;
    while (remaining > LENGTH_EPSILON) {
      const double take = std::min(span - length_, remaining);
      sum_ += static_cast<double>(sample) * take;
      length_ += take;
      remaining -= take;
      if (length_ >= span - LENGTH_EPSILON) {
        output.push_back(static_cast<float>(sum_ / span));
        sum_ = 0.0;
        length_ = 0.0;
      }
    }
  }
}

}  // namespace ember::logic::runtime
