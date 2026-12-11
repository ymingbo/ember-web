/*
 * ------------------------------------------------------------------------
 * 名称：sb2000-state-test.cpp
 * 说明：小霸王 SB2000 的整机存档与读档测试：6576 模式与 FC 兼容模式下，
 *       存档后继续运行与读档后重新运行得到完全相同的
 *       状态、画面与声音，读档后立即再存字节相同，换了盘片或没有通电的存档被拒绝。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：用合成的 BIOS 里手写的小程序（复位向量指向 $C000）：
 *       6576 模式下启动时进入 6576 模式、开定时器、给语音芯片送码流、
 *       打开方波，主循环里计数、写 DAC 与精灵 DMA；
 *       FC 兼容模式的程序放在扩展 RAM 的最后一个 16K 块里，由 $4301 写 $55 切换过去；
 *       存档点选在一帧中间，存档前动过键盘与鼠标。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "bootstrap/machines/sb2000/sb2000.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/input-event.hpp"
#include "contracts/hardware/media-restorer.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "fc-test-support.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/tape-deck/tape-deck.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::Sb2000Machine;
using ember::logic::hardware::StandardFloppyDrive;
using ember::logic::hardware::TapeDeck;
using ember::test::Assembler;

/** 调用并取出错误码；没有抛出时返回空串。 */
template <typename Function>
std::string errorCodeOf(Function&& call) {
  try {
    call();
  } catch (const ember::shared::CoreError& error) {
    return error.code();
  }
  return {};
}

/** 6576 模式的程序，放在 $C000。 */
std::vector<std::uint8_t> nativeProgram() {
  Assembler main(0xC000);
  main.ldaImm(0x65).staAbs(0x4031);  // 进入 6576 模式
  main.ldaImm(0x76).staAbs(0x4031);
  main.ldaImm(0x30).staAbs(0x4035);  // 定时器：预置值与允许
  main.ldaImm(0x80).staAbs(0x4034);
  main.ldaImm(0x0A).staAbs(0x4302);  // 语音：命令字节与几个码流字节
  main.ldaImm(0x5B).staAbs(0x4302);
  main.ldaImm(0x3C).staAbs(0x4302);
  main.ldaImm(0x01).staAbs(0x4015);  // 方波 1
  main.ldaImm(0x9F).staAbs(0x4000);
  main.ldaImm(0x40).staAbs(0x4002);
  main.ldaImm(0x08).staAbs(0x4003);
  main.ldaImm(0x1E).staAbs(0x2001);  // 显示背景与精灵
  const std::uint16_t loop = main.here();
  main.incAbs(0x10).bne(loop).incAbs(0x11);
  main.ldaAbs(0x11).staAbs(0x0300).staAbs(0x4027);
  main.ldaImm(0x02).staAbs(0x4014);  // 精灵 DMA
  main.ldaImm(0x20).staAbs(0x2006);  // 把计数写进名称表
  main.ldaImm(0x00).staAbs(0x2006);
  main.ldaAbs(0x11).staAbs(0x2007);
  main.jmp(loop);
  return main.bytes();
}

/** FC 兼容模式的程序，放在扩展 RAM 最后一个 16K 块的 $E100。 */
std::vector<std::uint8_t> fcProgram() {
  Assembler main(0xE100);
  main.ldaImm(0x01).staAbs(0x4015);  // 方波 1
  main.ldaImm(0x9F).staAbs(0x4000);
  main.ldaImm(0x40).staAbs(0x4002);
  main.ldaImm(0x08).staAbs(0x4003);
  main.ldaImm(0x1E).staAbs(0x2001);  // 显示背景与精灵
  const std::uint16_t loop = main.here();
  main.incAbs(0x10).bne(loop).incAbs(0x11);
  main.ldaAbs(0x11).staAbs(0x0300).staAbs(0x4011);
  main.ldaImm(0x01).staAbs(0x4016);  // 手柄口：锁存再读
  main.ldaImm(0x00).staAbs(0x4016);
  main.ldaAbs(0x4016).staAbs(0x0301);
  main.ldaImm(0x20).staAbs(0x2006);  // 把计数写进名称表
  main.ldaImm(0x00).staAbs(0x2006);
  main.ldaAbs(0x11).staAbs(0x2007);
  main.jmp(loop);
  return main.bytes();
}

/** 合成的 BIOS：$C000 放 6576 模式的程序，三个向量都指向它。 */
std::vector<std::uint8_t> biosWithProgram() {
  std::vector<std::uint8_t> bios(Sb2000Machine::BIOS_SIZE, 0xEA);
  const auto program = nativeProgram();
  std::copy(program.begin(), program.end(), bios.begin() + 0x4000);
  for (std::size_t vector = 0; vector < 3; ++vector) {
    bios[0x7FFA + vector * 2] = 0x00;
    bios[0x7FFA + vector * 2 + 1] = 0xC0;
  }
  return bios;
}

std::vector<std::uint32_t> pixelsOf(const Sb2000Machine& machine) {
  const hw::FrameBuffer frame = machine.frame();
  return {frame.pixels.begin(), frame.pixels.end()};
}

std::vector<float> drainAudio(Sb2000Machine& machine) {
  std::vector<float> samples;
  machine.takeAudio(samples);
  return samples;
}

/** 经调试接口写扩展 RAM。 */
void writeExtendedRam(Sb2000Machine& machine, std::uint32_t offset, const std::vector<std::uint8_t>& bytes) {
  machine.debugger()->writeMemory("board.extendedRam", offset, bytes);
}

/** 装好盘片、按着一个键、动过鼠标并通电的主机。 */
struct Rig {
  Rig() : drive(std::make_shared<StandardFloppyDrive>()), machine(biosWithProgram(), nullptr, nullptr, drive) {
    drive->insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, "games/a.img");
    machine.powerOn();
    machine.input(hw::KeyInput{"KeyA", true});
    hw::MouseInput mouse;
    mouse.dx = 5;
    mouse.dy = -3;
    mouse.buttons = 1;
    machine.input(mouse);
  }

  /** 把 FC 兼容模式的程序放进扩展 RAM，再让主机切换过去。 */
  void enterFcMode() {
    writeExtendedRam(machine, 0x1E100, fcProgram());
    writeExtendedRam(machine, 0x1FFFA, {0x00, 0xE1, 0x00, 0xE1, 0x00, 0xE1});
    machine.debugger()->writeMemory("cpu", 0x4301, std::vector<std::uint8_t>{0x55});
  }

  std::shared_ptr<StandardFloppyDrive> drive;
  Sb2000Machine machine;
};

/** 存档后继续运行与读档后重新运行，状态、画面与声音必须完全相同。 */
void expectExactRestore(Sb2000Machine& machine) {
  machine.runFrame();
  machine.runFrame();
  machine.run(26'601'712 / 50 / 3);
  drainAudio(machine);
  const std::vector<std::uint8_t> saved = machine.saveState();

  for (int frame = 0; frame < 5; ++frame) machine.runFrame();
  const std::vector<std::uint8_t> expectedState = machine.saveState();
  const std::vector<std::uint32_t> expectedPixels = pixelsOf(machine);
  const std::vector<float> expectedAudio = drainAudio(machine);
  ASSERT_NE(expectedState, saved) << "又运行了 5 帧，状态应当变了";
  ASSERT_FALSE(expectedAudio.empty());

  machine.loadState(saved);
  EXPECT_EQ(machine.saveState(), saved) << "读档后立即再存，字节应当相同";
  drainAudio(machine);
  for (int frame = 0; frame < 5; ++frame) machine.runFrame();
  EXPECT_EQ(machine.saveState(), expectedState);
  EXPECT_EQ(pixelsOf(machine), expectedPixels);
  EXPECT_EQ(drainAudio(machine), expectedAudio);
}

TEST(Sb2000MachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGaveIn6576Mode) {
  Rig rig;
  expectExactRestore(rig.machine);
}

TEST(Sb2000MachineState, RunningAfterLoadingGivesExactlyWhatRunningAfterSavingGaveInFcMode) {
  Rig rig;
  rig.enterFcMode();
  rig.machine.runFrame();
  ASSERT_TRUE(rig.machine.fcMode());
  expectExactRestore(rig.machine);
}

TEST(Sb2000MachineState, ASaveFromFcModeRestoresFcModeOnAMachineThatWasIn6576Mode) {
  Rig rig;
  rig.enterFcMode();
  rig.machine.runFrame();
  rig.machine.runFrame();
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  Sb2000Machine other(biosWithProgram(), nullptr, nullptr, rig.drive);
  other.powerOn();
  other.runFrame();
  ASSERT_FALSE(other.fcMode());
  other.loadState(saved);
  EXPECT_TRUE(other.fcMode());
  EXPECT_EQ(other.saveState(), saved);
}

TEST(Sb2000MachineState, RefusesWhilePoweredOffAndRejectsABrokenSave) {
  Sb2000Machine machine(biosWithProgram());
  EXPECT_TRUE(machine.supportsState());
  EXPECT_EQ(errorCodeOf([&] { static_cast<void>(machine.saveState()); }), std::string(hw::ERROR_STATE_UNSUPPORTED));

  machine.powerOn();
  machine.runFrame();
  const std::vector<std::uint8_t> saved = machine.saveState();
  const std::vector<std::uint8_t> truncated(saved.begin(), saved.begin() + static_cast<std::ptrdiff_t>(saved.size() / 2));
  EXPECT_EQ(errorCodeOf([&] { machine.loadState(truncated); }), std::string(hw::ERROR_STATE_CORRUPT));
}

TEST(Sb2000MachineState, TheDiskInTheDriveMustBeTheOneThatWasThereWhenSaving) {
  Rig rig;
  rig.machine.runFrame();
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  // 程序在存档之后写了盘：还是同一张盘，可以读档
  rig.drive->writeByte(100, 0x42);
  EXPECT_NO_THROW(rig.machine.loadState(saved));

  // 换了一张盘（来源不同）、取出了盘片：拒绝
  rig.drive->insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, "games/b.img");
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
  rig.drive->ejectImage();
  EXPECT_EQ(errorCodeOf([&] { rig.machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
}

/** 静音的磁带来源，总长 20 秒。 */
class SilentTape final : public hw::TapeSource {
 public:
  std::size_t read(std::int16_t* interleaved, std::size_t frames) override {
    const std::size_t count = std::min<std::size_t>(frames, TOTAL_FRAMES - position_);
    std::fill(interleaved, interleaved + count * 2, std::int16_t{0});
    position_ += count;
    return count;
  }
  void rewind() override { position_ = 0; }
  void seek(std::uint64_t frame) override { position_ = std::min<std::uint64_t>(frame, TOTAL_FRAMES); }
  [[nodiscard]] double durationSeconds() const override { return 20.0; }
  [[nodiscard]] bool stereo() const override { return false; }

 private:
  static constexpr std::uint64_t TOTAL_FRAMES = 20ULL * hw::TapeSource::SAMPLE_RATE;
  std::uint64_t position_{0};
};

/** 介质还原的替身：盘片用大小相同的空镜像、磁带用静音来源，记下调用；设了 failure 时按它报错。 */
class FakeRestorer final : public hw::MediaRestorer {
 public:
  void restoreFloppy(hw::FloppyDrive& drive, const std::string& source) override {
    floppies.push_back(source);
    if (!failure.empty()) throw hw::StateReader::corrupt(failure);
    if (source.empty()) {
      drive.ejectImage();
    } else {
      drive.insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, source);
    }
  }
  void restoreTape(hw::TapeControl& deck, const std::string& path) override {
    tapes.push_back(path);
    if (!failure.empty()) throw hw::StateReader::corrupt(failure);
    if (path.empty()) {
      deck.eject();
    } else {
      deck.load(std::make_unique<SilentTape>(), path);
    }
  }

  std::vector<std::string> floppies;
  std::vector<std::string> tapes;
  std::string failure;
};

TEST(Sb2000MachineState, AWrongDiskIsPutBackFromTheSavedSourceWhenTheDriveHasARestorer) {
  Rig rig;
  FakeRestorer restorer;
  rig.drive->setRestorer(&restorer);
  rig.machine.runFrame();
  const std::vector<std::uint8_t> saved = rig.machine.saveState();

  rig.drive->insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, "games/b.img");
  EXPECT_NO_THROW(rig.machine.loadState(saved));
  EXPECT_EQ(rig.drive->source(), "games/a.img");
  EXPECT_EQ(restorer.floppies, std::vector<std::string>{"games/a.img"});

  rig.drive->ejectImage();
  EXPECT_NO_THROW(rig.machine.loadState(saved));
  EXPECT_TRUE(rig.drive->inserted());
  EXPECT_EQ(rig.drive->source(), "games/a.img");

  restorer.floppies.clear();
  EXPECT_NO_THROW(rig.machine.loadState(saved));
  EXPECT_TRUE(restorer.floppies.empty()) << "盘片本来就对，不用还原";
  rig.drive->setRestorer(nullptr);
}

TEST(Sb2000MachineState, ADiskSavedAsEmptyIsEjectedAndAFailedRestoreIsRefused) {
  const auto drive = std::make_shared<StandardFloppyDrive>();
  Sb2000Machine machine(biosWithProgram(), nullptr, nullptr, drive);
  FakeRestorer restorer;
  drive->setRestorer(&restorer);
  machine.powerOn();
  machine.runFrame();
  const std::vector<std::uint8_t> saved = machine.saveState();

  drive->insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, "games/c.img");
  EXPECT_NO_THROW(machine.loadState(saved));
  EXPECT_FALSE(drive->inserted()) << "存档时没有盘，读档后取出";

  drive->insertImage(std::vector<std::uint8_t>(1440 * 1024, 0), false, "games/c.img");
  restorer.failure = "盘片文件不存在";
  EXPECT_EQ(errorCodeOf([&] { machine.loadState(saved); }), std::string(hw::ERROR_STATE_CORRUPT));
  drive->setRestorer(nullptr);
}

TEST(Sb2000MachineState, TheTapeIsPutBackAtTheSavedPositionAndKeepsPlaying) {
  const auto deck = std::make_shared<TapeDeck>();
  deck->load(std::make_unique<SilentTape>(), "tapes/a.wav");
  FakeRestorer restorer;
  deck->setRestorer(&restorer);
  Sb2000Machine machine(biosWithProgram(), nullptr, nullptr, nullptr, deck);
  machine.powerOn();
  deck->seek(3.0);
  deck->play();
  for (int frame = 0; frame < 5; ++frame) machine.runFrame();
  ASSERT_EQ(deck->mode(), hw::TapeMode::Playing);
  const double savedPosition = deck->positionSeconds();
  const std::vector<std::uint8_t> saved = machine.saveState();

  // 磁带被换掉、已经停下来：读档后换回原来的那盘，位置回到存档时还在播放
  deck->stop();
  deck->load(std::make_unique<SilentTape>(), "tapes/b.wav");
  machine.loadState(saved);
  EXPECT_EQ(deck->name(), "tapes/a.wav");
  EXPECT_EQ(restorer.tapes, std::vector<std::string>{"tapes/a.wav"});
  EXPECT_EQ(deck->mode(), hw::TapeMode::Playing);
  EXPECT_NEAR(deck->positionSeconds(), savedPosition, 0.001);

  // 存档时在原来那盘磁带上：不用换，只回到那个位置
  restorer.tapes.clear();
  deck->seek(15.0);
  machine.loadState(saved);
  EXPECT_TRUE(restorer.tapes.empty());
  EXPECT_NEAR(deck->positionSeconds(), savedPosition, 0.001);
  deck->setRestorer(nullptr);
}

TEST(Sb2000MachineState, ATapeLoadedAfterSavingIsEjectedByTheRestorer) {
  const auto deck = std::make_shared<TapeDeck>();
  FakeRestorer restorer;
  deck->setRestorer(&restorer);
  Sb2000Machine machine(biosWithProgram(), nullptr, nullptr, nullptr, deck);
  machine.powerOn();
  machine.runFrame();
  const std::vector<std::uint8_t> saved = machine.saveState();

  deck->load(std::make_unique<SilentTape>(), "tapes/a.wav");
  machine.loadState(saved);
  EXPECT_FALSE(deck->loaded()) << "存档时没有磁带，读档后取出";
  EXPECT_EQ(restorer.tapes, std::vector<std::string>{""});
  deck->setRestorer(nullptr);
}

}  // namespace
