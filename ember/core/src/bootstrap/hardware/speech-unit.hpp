/*
 * ------------------------------------------------------------------------
 * 名称：speech-unit.hpp
 * 说明：语音装配件：语音芯片与它的混音器接在一起，芯片的输出电平按主时钟时间混进 APU 的采样；
 *       步步高、邦谷、小霸王 97、裕兴四种学习机与设备类型 speech-lpc 共用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：小霸王 SB2000 的语音经自己的声音通路（PSG）输出，不用本装配件；
 *       上电时芯片与混音器一起清空，复位只复位芯片，混音器保留尚未混入的电平变化。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <vector>

#include "bootstrap/hardware/voice-mixer.hpp"
#include "contracts/hardware/scheduler.hpp"
#include "logic/hardware/speech-lpc/speech-lpc.hpp"

namespace ember::bootstrap::hardware {

/** 语音芯片与它的混音器。芯片的电平回调指向本对象，所以本对象不能复制或移动。 */
class SpeechUnit {
 public:
  /**
   * 创建语音芯片并把它的输出电平接到混音器。
   *
   * @param scheduler 主机的调度器，芯片按它的时间合成，混音器按它的时间记下电平变化。
   * @param masterClockHz 主时钟频率。
   * @param variant 芯片的接线变体。
   */
  SpeechUnit(contracts::hardware::Scheduler& scheduler, double masterClockHz,
             logic::hardware::SpeechLpc::Variant variant);

  SpeechUnit(const SpeechUnit&) = delete;
  SpeechUnit& operator=(const SpeechUnit&) = delete;
  SpeechUnit(SpeechUnit&&) = delete;
  SpeechUnit& operator=(SpeechUnit&&) = delete;
  ~SpeechUnit() = default;

  /** 语音芯片，主板按各自的接线读写它。 */
  [[nodiscard]] logic::hardware::SpeechLpc& chip() { return chip_; }
  [[nodiscard]] const logic::hardware::SpeechLpc& chip() const { return chip_; }

  /**
   * 上电或复位。
   *
   * @param power true 为上电：芯片与混音器都清空；false 为复位：只复位芯片。
   */
  void reset(bool power);

  /** 把上次混音之后到现在的语音电平混进 samples（主机取声音时调用）。 */
  void mixInto(std::vector<float>& samples);

  /** 存档：语音芯片与混音器。 */
  void saveState(contracts::hardware::StateWriter& out) const;
  /** 读档：调度器已经按存档恢复了时钟。 */
  void loadState(contracts::hardware::StateReader& in);

 private:
  /** 主机的调度器，取当前时间。 */
  contracts::hardware::Scheduler& scheduler_;
  /** 语音芯片。 */
  logic::hardware::SpeechLpc chip_;
  /** 芯片输出电平的混音器。 */
  VoiceMixer mixer_;
};

}  /* namespace ember::bootstrap::hardware */
