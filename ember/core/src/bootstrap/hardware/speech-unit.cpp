/*
 * ------------------------------------------------------------------------
 * 名称：speech-unit.cpp
 * 说明：语音装配件的实现，见 speech-unit.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/speech-unit.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

/** 芯片每次改变输出电平，都按调度器的当前时间记进混音器。 */
SpeechUnit::SpeechUnit(hw::Scheduler& scheduler, double masterClockHz,
                       logic::hardware::SpeechLpc::Variant variant)
    : scheduler_(scheduler), chip_(scheduler, masterClockHz, variant) {
  chip_.onLevel = [this](double level) { mixer_.note(scheduler_.now(), level); };
}

/** 上电时连混音器一起清空；复位时时钟不归零，混音器继续按原来的时间混音。 */
void SpeechUnit::reset(bool power) {
  if (power) mixer_.reset();
  chip_.reset(power);
}

void SpeechUnit::mixInto(std::vector<float>& samples) { mixer_.mixInto(samples, scheduler_.now()); }

void SpeechUnit::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("SPCH"));
  chip_.saveState(out);
  mixer_.saveState(out);
}

void SpeechUnit::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("SPCH"));
  chip_.loadState(in);
  mixer_.loadState(in);
}

}  /* namespace ember::bootstrap::hardware */
