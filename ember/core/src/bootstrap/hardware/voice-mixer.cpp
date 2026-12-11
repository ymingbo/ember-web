/*
 * ------------------------------------------------------------------------
 * 名称：voice-mixer.cpp
 * 说明：语音芯片输出电平混音器的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/voice-mixer.hpp"

#include <algorithm>
#include <cstddef>

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

/** 读档时接受的电平变化条数上限（正常下每一帧只有几百条）。 */
constexpr std::uint32_t MAX_STATE_CHANGES = 1U << 20U;

}  /* namespace */

void VoiceMixer::reset() {
  changes_.clear();
  level_ = 0;
  mixedUntil_ = 0;
}

void VoiceMixer::note(hw::MasterTime when, double level) { changes_.emplace_back(when, level); }

void VoiceMixer::mixInto(std::vector<float>& samples, hw::MasterTime now) {
  if (samples.empty()) return;
  const double from = static_cast<double>(mixedUntil_);
  const double span = std::max(0.0, static_cast<double>(now) - from);
  std::size_t consumed = 0;
  for (std::size_t index = 0; index < samples.size(); ++index) {
    const double moment = from + span * static_cast<double>(index + 1) / static_cast<double>(samples.size());
    while (consumed < changes_.size() && static_cast<double>(changes_[consumed].first) <= moment) level_ = changes_[consumed++].second;
    samples[index] = std::clamp(samples[index] + static_cast<float>(level_), -1.0F, 1.0F);
  }
  changes_.erase(changes_.begin(), changes_.begin() + static_cast<std::ptrdiff_t>(consumed));
  mixedUntil_ = now;
}

void VoiceMixer::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("VMIX"));
  out.u32(static_cast<std::uint32_t>(changes_.size()));
  for (const auto& [when, level] : changes_) {
    out.i64(when);
    out.f64(level);
  }
  out.f64(level_);
  out.i64(mixedUntil_);
}

void VoiceMixer::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("VMIX"));
  const std::uint32_t count = in.u32();
  if (count > MAX_STATE_CHANGES) throw hw::StateReader::corrupt("语音混音器记下的电平变化太多");
  changes_.clear();
  for (std::uint32_t index = 0; index < count; ++index) {
    const hw::MasterTime when = in.i64();
    changes_.emplace_back(when, in.f64());
  }
  level_ = in.f64();
  mixedUntil_ = in.i64();
}

}  /* namespace ember::bootstrap::hardware */
