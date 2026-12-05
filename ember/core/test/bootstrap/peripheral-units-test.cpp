/*
 * ------------------------------------------------------------------------
 * 名称：peripheral-units-test.cpp
 * 说明：语音与软驱两个装配件的测试：芯片电平混进声音、上电后没有声音、
 *       软驱控制器按主时钟换算步长并接上驱动器 A。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：语音芯片与软驱控制器都用真实模块；芯片的电平变化直接经它的回调送出。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "bootstrap/hardware/fdc-unit.hpp"
#include "bootstrap/hardware/peripheral-timing.hpp"
#include "bootstrap/hardware/speech-unit.hpp"
#include "contracts/hardware/interrupt-sink.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::hardware::FdcUnit;
using ember::bootstrap::hardware::SpeechUnit;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::SpeechLpc;
using ember::logic::hardware::StandardFloppyDrive;

/** 主时钟频率：定软驱步长时所用的频率，与 NTSC 的 21.477272 MHz。 */
constexpr double REFERENCE_CLOCK_HZ = 26'601'712.0;
constexpr double NTSC_CLOCK_HZ = 21'477'272.0;
/** 软驱控制器的 DOR 寄存器号与“驱动器 A 的马达开、不复位”的写入值。 */
constexpr unsigned REGISTER_DOR = 2;
constexpr std::uint8_t DOR_MOTOR_A_ON = 0x14;
/** 芯片送出的电平。 */
constexpr double LEVEL = 0.25;

/** 不产生中断的接收方。 */
class NullSink final : public hw::InterruptSink {
 public:
  void raise(std::uint8_t /*sourceMask*/) override {}
};

TEST(SpeechUnit, TheLevelOfTheChipIsMixedIntoTheSound) {
  MasterScheduler scheduler;
  SpeechUnit unit(scheduler, REFERENCE_CLOCK_HZ, SpeechLpc::Variant::Subor);
  unit.chip().onLevel(LEVEL);
  std::vector<float> samples(2, 0.0F);
  unit.mixInto(samples);
  EXPECT_FLOAT_EQ(samples[0], static_cast<float>(LEVEL));
  EXPECT_FLOAT_EQ(samples[1], static_cast<float>(LEVEL));
}

TEST(SpeechUnit, PowerOnSilencesTheVoice) {
  MasterScheduler scheduler;
  SpeechUnit unit(scheduler, REFERENCE_CLOCK_HZ, SpeechLpc::Variant::Subor);
  unit.chip().onLevel(LEVEL);
  unit.reset(true);
  std::vector<float> samples(1, 0.0F);
  unit.mixInto(samples);
  EXPECT_FLOAT_EQ(samples[0], 0.0F);
}

TEST(FdcUnit, TheStepFollowsTheMasterClock) {
  EXPECT_EQ(ember::bootstrap::hardware::fdcStepTicks(REFERENCE_CLOCK_HZ), 64);
  EXPECT_EQ(ember::bootstrap::hardware::fdcStepTicks(NTSC_CLOCK_HZ), 52) << "按主时钟频率的比例换算并四舍五入";
}

TEST(FdcUnit, TheDriveIsWiredAsDriveA) {
  MasterScheduler scheduler;
  NullSink sink;
  StandardFloppyDrive drive;
  FdcUnit unit(scheduler, sink, NTSC_CLOCK_HZ, drive);
  unit.reset(true);
  unit.controller().writeRegister(REGISTER_DOR, DOR_MOTOR_A_ON);
  EXPECT_TRUE(drive.motorRunning()) << "DOR 里驱动器 A 的马达位开动了这个驱动器";
}

}  /* namespace */
