/*
 * ------------------------------------------------------------------------
 * 名称：text-typist-test.cpp
 * 说明：文字输入的测试：文字换算成按键（大小写与符号带 Shift、换行、跳过不能输入的字符）、
 *       输入器按帧发出按键、等用户松开修饰键、停止与断电时松开按着的键、经路由器推进。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：测试用主机把其余功能转给一台真的 FcMachine，只记录收到的按键事件并可以改变电源状态。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "bootstrap/machines/fc/fc.hpp"
#include "infra/input/input-binding-registry.hpp"
#include "logic/input/pad-input-router.hpp"
#include "logic/input/text-keys.hpp"
#include "logic/input/text-typist.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::infra::input::InputBindingRegistry;
using ember::infra::input::InputBindingRegistryOptions;
using ember::logic::input::PadInputRouter;
using ember::logic::input::planTyping;
using ember::logic::input::TextTypist;
using ember::logic::input::TypedKey;
using ember::logic::input::TypingPlan;
using ember::logic::input::TypingReport;

/** 记录收到的按键事件（“键+”按下、“键-”松开）的主机：其余转给内部的 FcMachine。 */
class RecordingMachine final : public hw::Machine {
 public:
  void powerOn() override { inner.powerOn(); }
  void powerOff() override { inner.powerOff(); }
  void softReset() override { inner.softReset(); }
  [[nodiscard]] bool isPoweredOn() const override { return powered; }
  void run(hw::MasterTime ticks) override { inner.run(ticks); }
  void runFrame() override { inner.runFrame(); }
  [[nodiscard]] hw::FrameBuffer frame() const override { return inner.frame(); }
  [[nodiscard]] double framesPerSecond() const override { return inner.framesPerSecond(); }
  [[nodiscard]] unsigned audioSampleRate() const override { return inner.audioSampleRate(); }
  void takeAudio(std::vector<float>& samples) override { inner.takeAudio(samples); }
  void input(const hw::InputEvent& event) override {
    if (const auto* key = std::get_if<hw::KeyInput>(&event)) log.push_back(key->code + (key->down ? "+" : "-"));
  }
  [[nodiscard]] bool keyboardIsMachineInput() const override { return true; }
  [[nodiscard]] hw::CpuRegisters cpuRegisters() const override { return inner.cpuRegisters(); }
  [[nodiscard]] const hw::Clock& clock() const override { return inner.clock(); }
  hw::CartridgeSlot& cartridgeSlot() override { return inner.cartridgeSlot(); }
  hw::IrqOutput& cartridgeIrq() override { return inner.cartridgeIrq(); }
  [[nodiscard]] unsigned padPortCount() const override { return 0; }
  void setButtons(unsigned, std::uint8_t) override {}

  ember::bootstrap::FcMachine inner;
  bool powered{true};
  std::vector<std::string> log;
};

/** 输入器、记录结果的回调与测试主机。 */
struct Rig {
  Rig() : typist([this](const TypingReport& report) { reports.push_back(report); }) {}

  /** 主机完成 count 帧。 */
  void frames(int count) {
    for (int i = 0; i < count; ++i) typist.frameCompleted(machine, held);
  }

  TextTypist typist;
  RecordingMachine machine;
  std::set<std::string> held;
  std::vector<TypingReport> reports;
};

/** 足够敲完一个字符的帧数。 */
constexpr int kPlenty = 100;

TEST(TextKeys, LettersDigitsAndPunctuationUseTheUsKeyboardPositions) {
  const TypingPlan plan = planTyping("print \"hello\"");
  ASSERT_EQ(plan.keys.size(), 13u);
  EXPECT_EQ(plan.skipped, 0u);
  EXPECT_EQ(plan.keys[0].code, "KeyP");
  EXPECT_FALSE(plan.keys[0].shift);
  EXPECT_EQ(plan.keys[5].code, "Space");
  EXPECT_EQ(plan.keys[6].code, "Quote");
  EXPECT_TRUE(plan.keys[6].shift) << "双引号是 Shift+'";
  EXPECT_EQ(plan.keys[12].code, "Quote");
}

TEST(TextKeys, CapitalLettersAndShiftedSymbolsHoldShift) {
  const TypingPlan plan = planTyping("A1!(_");
  ASSERT_EQ(plan.keys.size(), 5u);
  EXPECT_EQ(plan.keys[0].code, "KeyA");
  EXPECT_TRUE(plan.keys[0].shift);
  EXPECT_EQ(plan.keys[1].code, "Digit1");
  EXPECT_FALSE(plan.keys[1].shift);
  EXPECT_EQ(plan.keys[2].code, "Digit1");
  EXPECT_TRUE(plan.keys[2].shift);
  EXPECT_EQ(plan.keys[3].code, "Digit9");
  EXPECT_TRUE(plan.keys[3].shift);
  EXPECT_EQ(plan.keys[4].code, "Minus");
  EXPECT_TRUE(plan.keys[4].shift);
}

TEST(TextKeys, LineBreaksAreOneEnterAndTabIsTheTabKey) {
  const TypingPlan plan = planTyping("a\r\nb\rc\n\t");
  ASSERT_EQ(plan.keys.size(), 7u);
  EXPECT_EQ(plan.keys[1].code, "Enter") << "\\r\\n 只算一次回车";
  EXPECT_EQ(plan.keys[3].code, "Enter");
  EXPECT_EQ(plan.keys[5].code, "Enter");
  EXPECT_EQ(plan.keys[6].code, "Tab");
}

TEST(TextKeys, CharactersThatCannotBeTypedAreSkippedAndCounted) {
  const TypingPlan plan = planTyping("a中文b\x01");
  EXPECT_EQ(plan.keys.size(), 2u);
  EXPECT_EQ(plan.skipped, 3u) << "两个汉字加一个控制字符";
}

TEST(TextTypist, ATypedKeyIsHeldForSeveralFramesThenReleased) {
  Rig rig;
  rig.typist.start(planTyping("a"));
  rig.frames(TextTypist::KEY_HOLD_FRAMES);
  EXPECT_EQ(rig.machine.log, (std::vector<std::string>{"KeyA+"}));
  EXPECT_TRUE(rig.typist.active());
  rig.frames(1);
  EXPECT_EQ(rig.machine.log, (std::vector<std::string>{"KeyA+", "KeyA-"}));
  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_EQ(rig.reports[0].typed, 1u);
  EXPECT_FALSE(rig.reports[0].aborted);
  EXPECT_FALSE(rig.typist.active());
}

TEST(TextTypist, AShiftedKeyPressesShiftFirstAndReleasesItLast) {
  Rig rig;
  rig.typist.start(planTyping("A"));
  rig.frames(kPlenty);
  EXPECT_EQ(rig.machine.log, (std::vector<std::string>{"ShiftLeft+", "KeyA+", "KeyA-", "ShiftLeft-"}));
  EXPECT_EQ(rig.reports.size(), 1u);
}

TEST(TextTypist, TwoIdenticalCharactersAreSeparatedByARelease) {
  Rig rig;
  rig.typist.start(planTyping("ll"));
  rig.frames(kPlenty);
  EXPECT_EQ(rig.machine.log, (std::vector<std::string>{"KeyL+", "KeyL-", "KeyL+", "KeyL-"}));
  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_EQ(rig.reports[0].typed, 2u);
}

TEST(TextTypist, WaitsUntilTheUserReleasesCtrlAltAndShift) {
  Rig rig;
  rig.held = {"ControlLeft", "ShiftLeft"};
  rig.typist.start(planTyping("a"));
  rig.frames(20);
  EXPECT_TRUE(rig.machine.log.empty());
  EXPECT_TRUE(rig.typist.active());
  rig.held.clear();
  rig.frames(kPlenty);
  EXPECT_EQ(rig.machine.log, (std::vector<std::string>{"KeyA+", "KeyA-"}));
}

TEST(TextTypist, AbortReleasesTheKeysItHoldsAndReportsTheCharactersAlreadyTyped) {
  Rig rig;
  rig.typist.start(planTyping("aB"));
  // 第一个字符敲完后，第二个字符已按下 Shift 与字符键
  while (rig.machine.log.size() < 4) rig.frames(1);
  EXPECT_EQ(rig.machine.log.back(), "KeyB+");
  rig.typist.abort(rig.machine);
  EXPECT_EQ(rig.machine.log, (std::vector<std::string>{"KeyA+", "KeyA-", "ShiftLeft+", "KeyB+", "KeyB-", "ShiftLeft-"}));
  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_EQ(rig.reports[0].typed, 1u);
  EXPECT_TRUE(rig.reports[0].aborted);
  EXPECT_FALSE(rig.typist.active());
}

TEST(TextTypist, PoweringOffEndsTheTypingWithoutTouchingTheMachine) {
  Rig rig;
  rig.typist.start(planTyping("abc"));
  rig.frames(1);
  rig.machine.powered = false;
  rig.frames(1);
  EXPECT_EQ(rig.machine.log, (std::vector<std::string>{"KeyA+"}));
  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_TRUE(rig.reports[0].aborted);
}

TEST(TextTypist, TextWithNothingTypeableFinishesAtOnceAndCountsTheSkippedCharacters) {
  Rig rig;
  rig.typist.start(planTyping("中文"));
  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_EQ(rig.reports[0].typed, 0u);
  EXPECT_EQ(rig.reports[0].skipped, 2u);
  EXPECT_FALSE(rig.reports[0].aborted);
  EXPECT_FALSE(rig.typist.active());
}

TEST(TextTypist, TheRouterAdvancesTheTypistEachFrameAndDiscardsItWhenTheMachineChanges) {
  auto typist = std::make_shared<TextTypist>([](const TypingReport&) {});
  PadInputRouter router(std::make_shared<InputBindingRegistry>(InputBindingRegistryOptions{}), typist);
  RecordingMachine machine;
  typist->start(planTyping("ab"));
  router.frameCompleted(machine);
  EXPECT_EQ(machine.log, (std::vector<std::string>{"KeyA+"}));
  // 用户按着 Ctrl 时，路由器把它记在按着的键里，输入器等他松开
  typist->discard();
  typist->start(planTyping("b"));
  router.handle(hw::KeyInput{"ControlLeft", true}, machine);
  machine.log.clear();
  for (int i = 0; i < 20; ++i) router.frameCompleted(machine);
  EXPECT_TRUE(machine.log.empty());
  router.handle(hw::KeyInput{"ControlLeft", false}, machine);
  router.frameCompleted(machine);
  EXPECT_EQ(machine.log, (std::vector<std::string>{"KeyB+"}));
  router.machineChanged();
  EXPECT_FALSE(typist->active());
}

}  // namespace
