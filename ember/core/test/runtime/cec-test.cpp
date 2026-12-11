/*
 * ------------------------------------------------------------------------
 * 名称：cec-test.cpp
 * 说明：验证中华学习机（cec）：四个版本的真实 ROM（1.1a、1.21、CEC-E、CEC-2000）开机显示 BASIC 画面；
 *       进入汉字方式后拼音输入能出现候选字；CEC-E 与 CEC-2000 的 ROM 文件本身就带着各自的字库（320KB）；
 *       按住 TEST 键软复位进入自检，CEC-2000 的自检认出 256K 的辅存。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-07
 * 备注：真实 ROM 在仓库的 ember/roms，缺它们时对应用例跳过；
 *       按键与画面都用授权运行按精确的帧数推进，不受模拟线程多跑几帧的影响。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "../support/real-rom-support.hpp"

namespace {

namespace hw = ember::contracts::hardware;
namespace rt = ember::contracts::runtime;
using ember::test::readMachineRom;
using ember::test::RealRomBench;

/** 与左上角像素颜色不同的像素个数（画面上有没有内容）。 */
unsigned contentPixels(const rt::FrameImage& image) {
  unsigned total = 0;
  for (std::size_t index = 4; index + 3 < image.rgba.size(); index += 4) {
    if (!std::equal(image.rgba.begin(), image.rgba.begin() + 3, image.rgba.begin() + static_cast<std::ptrdiff_t>(index))) ++total;
  }
  return total;
}

/** 两个画面里颜色不同的像素个数。 */
std::size_t differingPixels(const rt::FrameImage& first, const rt::FrameImage& second) {
  std::size_t total = 0;
  for (std::size_t index = 0; index + 3 < first.rgba.size() && index + 3 < second.rgba.size(); index += 4) {
    if (!std::equal(first.rgba.begin() + static_cast<std::ptrdiff_t>(index), first.rgba.begin() + static_cast<std::ptrdiff_t>(index) + 3, second.rgba.begin() + static_cast<std::ptrdiff_t>(index))) ++total;
  }
  return total;
}

/** 开机后暂停，之后都按精确的帧数推进。 */
struct CecRig {
  explicit CecRig(std::vector<std::uint8_t> rom, const char* machine = "cec1") {
    rt::MachineBoot boot;
    boot.machine = machine;
    boot.rom = std::move(rom);
    boot.powerOn = true;
    boot.resume = false;
    bench.runtime->bootMachine(std::move(boot));
  }

  bool run(std::int64_t frames) { return bench.runtime->startRun({rt::RunUnit::Frames, frames}).get().stopped == "completed"; }

  void tap(const char* code) {
    bench.runtime->sendInput(hw::KeyInput{code, true});
    EXPECT_TRUE(run(6));
    bench.runtime->sendInput(hw::KeyInput{code, false});
    EXPECT_TRUE(run(10));
  }

  /** 进入汉字方式，用拼音输入法打出“ni”，返回这时的画面。 */
  rt::FrameImage typePinyinNi() {
    EXPECT_TRUE(run(600));
    tap("F6");
    EXPECT_TRUE(run(100));
    tap("F2");
    tap("KeyN");
    tap("KeyI");
    EXPECT_TRUE(run(30));
    return bench.runtime->captureFrame();
  }

  RealRomBench bench;

  /** 文本页 1（$0400-$07FF）的 24 行字符，位 7 去掉，读不出的字节显示成空格。 */
  std::vector<std::string> textRows() {
    std::vector<std::uint8_t> page(0x400);
    bench.runtime->useMachine([&](hw::Machine& machine) { machine.debugger()->readMemory("board.ram", 0x0400, page); });
    std::vector<std::string> rows;
    for (unsigned row = 0; row < 24; ++row) {
      const std::size_t start = (row & 7U) * 0x80U + (row >> 3) * 0x28U;
      std::string line;
      for (unsigned column = 0; column < 40; ++column) {
        const char value = static_cast<char>(page[start + column] & 0x7F);
        line += value >= 0x20 ? value : ' ';
      }
      rows.push_back(line);
    }
    return rows;
  }
};

/** 四个版本的 ROM 文件。 */
class CecRoms : public ::testing::TestWithParam<const char*> {};

/** ROM 文件所属的机型：1.1a 与 1.21 是 CEC-I，CEC-E，CEC-2000。 */
const char* machineOf(const std::string& file) {
  if (file == "cec-e.rom") return "cece";
  if (file == "cec-2000.rom") return "cec2000";
  return "cec1";
}

TEST_P(CecRoms, BootsToABasicScreenWithContentAndNoErrors) {
  const std::string file = GetParam();
  const auto rom = readMachineRom(file);
  if (rom.empty()) GTEST_SKIP() << "没有找到 ember/roms/" << file;
  CecRig rig(rom, machineOf(file));
  ASSERT_TRUE(rig.run(600));
  rig.bench.dump(file + "-0-boot");
  EXPECT_TRUE(rig.bench.errors->entries.empty());
  EXPECT_EQ(rig.bench.runtime->status().machine, machineOf(file));
  EXPECT_GT(contentPixels(rig.bench.runtime->captureFrame()), 500U);
}

TEST_P(CecRoms, ThePinyinInputOfTheHanziSystemOffersCandidates) {
  const std::string file = GetParam();
  const auto rom = readMachineRom(file);
  if (rom.empty()) GTEST_SKIP() << "没有找到 ember/roms/" << file;
  CecRig rig(rom, machineOf(file));
  const auto typed = rig.typePinyinNi();
  rig.bench.dump(file + "-1-pinyin");
  ASSERT_TRUE(rig.run(1));
  // 汉字屏的最下面是输入状态行：“拼音：ni”和六个候选字，没有汉字系统时这里是空的。
  const unsigned bottomRow = typed.height - 40;
  unsigned lit = 0;
  for (unsigned y = bottomRow; y < typed.height; ++y) {
    for (unsigned x = 0; x < typed.width; ++x) {
      const std::size_t at = (static_cast<std::size_t>(y) * typed.width + x) * 4;
      if (typed.rgba[at] != 0 || typed.rgba[at + 1] != 0 || typed.rgba[at + 2] != 0) ++lit;
    }
  }
  EXPECT_GT(lit, 600U) << "拼音输入的状态行与候选字应该显示出来";
  EXPECT_TRUE(rig.bench.errors->entries.empty());
}

INSTANTIATE_TEST_SUITE_P(Roms, CecRoms, ::testing::Values("cec-v1.1a.rom", "cec-v1.21.rom", "cec-e.rom", "cec-2000.rom"));

TEST(Cec, TheCecERomFileCarriesItsOwnFontChips) {
  const auto rom = readMachineRom("cec-e.rom");
  constexpr std::size_t kProgramSize = 64 * 1024;
  constexpr std::size_t kFontSize = 256 * 1024;
  if (rom.size() != kProgramSize + kFontSize) GTEST_SKIP() << "ember/roms/cec-e.rom 不是“64KB 主 ROM 加 256KB 字库”的 320KB 文件";
  std::vector<std::uint8_t> blankFont(rom.begin(), rom.begin() + static_cast<std::ptrdiff_t>(kProgramSize));
  blankFont.insert(blankFont.end(), kFontSize, 0);

  CecRig real(rom, "cece");
  const auto readable = real.typePinyinNi();
  CecRig blank(blankFont, "cece");
  const auto empty = blank.typePinyinNi();
  EXPECT_GT(differingPixels(readable, empty), 500U) << "文件里带的字库有字模，没有字模时汉字与英文字符都画不出来";
  EXPECT_TRUE(real.bench.errors->entries.empty());
  EXPECT_TRUE(blank.bench.errors->entries.empty());
}

TEST(Cec, TheCec2000RomFileCarriesItsOwnFontChips) {
  const auto rom = readMachineRom("cec-2000.rom");
  constexpr std::size_t kProgramSize = 64 * 1024;
  constexpr std::size_t kFontSize = 256 * 1024;
  if (rom.size() != kProgramSize + kFontSize) GTEST_SKIP() << "ember/roms/cec-2000.rom 不是“64KB 主 ROM 加 256KB 字库”的 320KB 文件";
  std::vector<std::uint8_t> blankFont(rom.begin(), rom.begin() + static_cast<std::ptrdiff_t>(kProgramSize));
  blankFont.insert(blankFont.end(), kFontSize, 0);

  CecRig real(rom, "cec2000");
  const auto readable = real.typePinyinNi();
  CecRig blank(blankFont, "cec2000");
  const auto empty = blank.typePinyinNi();
  EXPECT_GT(differingPixels(readable, empty), 500U) << "文件里带的字库有字模，没有字模时汉字与英文字符都画不出来";
  EXPECT_TRUE(real.bench.errors->entries.empty());
  EXPECT_TRUE(blank.bench.errors->entries.empty());
}

TEST(Cec, ResettingWhileHoldingTheTestKeyEntersTheSelfTest) {
  const auto rom = readMachineRom("cec-v1.21.rom");
  if (rom.empty()) GTEST_SKIP() << "没有找到 ember/roms/cec-v1.21.rom";
  CecRig plain(rom);
  ASSERT_TRUE(plain.run(600));
  plain.bench.runtime->reset(rt::ResetKind::Soft);
  ASSERT_TRUE(plain.run(120));
  CecRig held(rom);
  ASSERT_TRUE(held.run(600));
  held.bench.runtime->reset(rt::ResetKind::Soft, {"F8"});
  ASSERT_TRUE(held.run(120));
  held.bench.dump("cec-v1.21-2-selftest");
  EXPECT_GT(differingPixels(plain.bench.runtime->captureFrame(), held.bench.runtime->captureFrame()), 2000U) << "按住 TEST 复位进入自检，画面与普通复位不同";
}

TEST(Cec, TheCec2000SelfTestFindsTheFourBanksOfAuxiliaryRam) {
  const auto rom = readMachineRom("cec-2000.rom");
  if (rom.empty()) GTEST_SKIP() << "没有找到 ember/roms/cec-2000.rom";
  CecRig rig(rom, "cec2000");
  ASSERT_TRUE(rig.run(600));
  rig.bench.runtime->reset(rt::ResetKind::Soft, {"F8"});
  ASSERT_TRUE(rig.run(3600));
  rig.bench.dump("cec-2000-3-selftest");
  const std::vector<std::string> rows = rig.textRows();
  const auto rowWith = [&](const std::string& label) {
    const auto found = std::find_if(rows.begin(), rows.end(), [&](const std::string& row) { return row.find(label) != std::string::npos; });
    return found == rows.end() ? std::string() : *found;
  };
  EXPECT_NE(rowWith("AUXRAM").find("256K OK"), std::string::npos) << "辅存是四个 64K 的体：" << rowWith("AUXRAM");
  EXPECT_NE(rowWith("MAINRAM").find("64K OK"), std::string::npos) << rowWith("MAINRAM");
  EXPECT_NE(rowWith("ROM1").find("32K OK"), std::string::npos) << rowWith("ROM1");
  EXPECT_NE(rowWith("ROM2").find("32K OK"), std::string::npos) << rowWith("ROM2");
  EXPECT_TRUE(rig.bench.errors->entries.empty());
}

}  // namespace
