/*
 * ------------------------------------------------------------------------
 * 名称：voice-mixer.hpp
 * 说明：语音芯片输出电平的混音器：按主时钟时间记下电平变化，取声音时混进 APU 的采样；
 *       是语音装配件（speech-unit.hpp）的一部分。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * 备注：语音芯片与 APU 互不引用，只经语音装配件接在一起：芯片的电平回调调用 note，
 *       主机取声音时调用 mixInto。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <utility>
#include <vector>

#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::bootstrap::hardware {

/** 语音芯片的输出电平：按主时钟时间记下变化，取声音时混进 APU 的采样。 */
class VoiceMixer {
 public:
  /** 清空（上电与复位时）。 */
  void reset();
  /** 记一次电平变化。 */
  void note(contracts::hardware::MasterTime when, double level);
  /** 把 [上次混音的时间, now] 里的电平混进 samples（采样均匀分布在这段时间里）。 */
  void mixInto(std::vector<float>& samples, contracts::hardware::MasterTime now);
  /** 存档：还没有混进去的电平变化、当前电平与上次混音的时间。 */
  void saveState(contracts::hardware::StateWriter& out) const;
  void loadState(contracts::hardware::StateReader& in);

 private:
  std::vector<std::pair<contracts::hardware::MasterTime, double>> changes_;
  double level_{0};
  contracts::hardware::MasterTime mixedUntil_{0};
};

}  /* namespace ember::bootstrap::hardware */
