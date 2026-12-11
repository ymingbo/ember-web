/*
 * ------------------------------------------------------------------------
 * 名称：tape-probe-test.cpp
 * 说明：开发用的磁带探针：把真实的声像磁带放给真实的卡带或学习机，记录程序读带的结果，用来排查声像磁带偶发或固定不出画面；默认跳过，只在设置了环境变量时运行。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：环境变量 EMBER_TAPE_PROBE 选模式：blocks 是普里奇声像卡（plq）按块记录装载结果，timeline 是记录画面整页换掉的时刻；
 *       EMBER_PROBE_TARGET 选对象（plq、qls、pec9588、pec586、yuxing），EMBER_PROBE_TAPE 是 reference/tapes 里按名字排序的第几个声音文件（从 1 起），
 *       EMBER_PROBE_TRIALS 是“起始编号,次数”（编号同时决定开机后多等几帧，使磁带开始播放的相位各不相同），
 *       EMBER_PROBE_SEEK 与 EMBER_PROBE_SECONDS 是从磁带的第几秒开始放、放多少秒；blocks 模式还可用 EMBER_PROBE_WINDOW（“起,止”秒）记录程序判决磁带长短的过程；
 *       结果打印到标准输出，明细写到系统临时目录的 plq-probe；EMBER_PROBE_DUMP 非空时把换页时的画面存成 PPM。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "../support/real-rom-support.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "infra/media/disk-tape-store.hpp"

namespace {

namespace hw = ember::contracts::hardware;
namespace rt = ember::contracts::runtime;
using ember::test::findReference;
using ember::test::readMachineRom;
using ember::test::readReferenceFile;
using ember::test::RealRomBench;

/** 读环境变量；没有设置时为空。 */
std::string envText(const char* name) {
#ifdef _WIN32
  char* value = nullptr;
  std::size_t size = 0;
  if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) return {};
  std::string result(value);
  std::free(value);
  return result;
#else
  const char* value = std::getenv(name);
  return value == nullptr ? std::string() : std::string(value);
#endif
}

/** “甲,乙”形式的两个数；没有设置或格式不对时取默认值。 */
std::pair<double, double> envPair(const char* name, double first, double second) {
  const std::string text = envText(name);
  const auto comma = text.find(',');
  if (comma == std::string::npos) return {first, second};
  return {std::atof(text.substr(0, comma).c_str()), std::atof(text.substr(comma + 1).c_str())};
}

/** reference/tapes 下（含子文件夹）按路径排序的声音文件。 */
std::vector<std::filesystem::path> tapeFiles() {
  std::vector<std::filesystem::path> files;
  const auto directory = findReference("tapes");
  if (directory.empty()) return files;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(directory)) {
    const auto extension = entry.path().extension();
    if (entry.is_regular_file() && (extension == ".wav" || extension == ".mp3" || extension == ".m4a")) files.push_back(entry.path());
  }
  std::sort(files.begin(), files.end());
  return files;
}

/** 两个画面里颜色不同的像素个数。 */
std::size_t differingPixels(const std::vector<std::uint32_t>& first, std::span<const std::uint32_t> second) {
  if (first.size() != second.size()) return second.size();
  std::size_t total = 0;
  for (std::size_t index = 0; index < first.size(); ++index) total += first[index] != second[index] ? 1U : 0U;
  return total;
}

/** 把画面存成 PPM。 */
void dumpPicture(const std::filesystem::path& file, const hw::FrameBuffer& picture) {
  std::ofstream out(file, std::ios::binary);
  out << "P6\n" << picture.width << ' ' << picture.height << "\n255\n";
  for (const std::uint32_t pixel : picture.pixels) {
    const char rgb[3] = {static_cast<char>(pixel & 0xFF), static_cast<char>((pixel >> 8) & 0xFF), static_cast<char>((pixel >> 16) & 0xFF)};
    out.write(rgb, 3);
  }
}

/** 开机并进入读声像磁带的界面；trial 决定多等几帧，没有对应的 ROM 时返回空。 */
std::unique_ptr<RealRomBench> prepare(const std::string& target, int trial) {
  const auto card = [&](const char* plugin, const char* file) -> std::unique_ptr<RealRomBench> {
    const auto rom = readReferenceFile(file);
    if (rom.empty()) return nullptr;
    auto bench = std::make_unique<RealRomBench>(std::vector<std::string>{plugin});
    bench->boot(rom);
    if (!bench->run(300 + static_cast<std::uint64_t>(trial))) return nullptr;
    return bench;
  };
  const auto pyramid = [&](const char* machine, const char* romFile, const char* firstKey, const char* key) -> std::unique_ptr<RealRomBench> {
    const auto rom = readMachineRom(romFile);
    if (rom.empty()) return nullptr;
    auto bench = std::make_unique<RealRomBench>();
    bench->bootMachine(machine, rom);
    if (!bench->run(300)) return nullptr;
    bench->tap(firstKey, 8, 420);
    bench->tap(key, 8, 300 + static_cast<std::uint64_t>(trial));
    return bench;
  };
  if (target == "plq") return card("plq", "study_roms/普里奇/普里奇声像卡.nes");
  if (target == "qls") return card("qls", "study_roms/普里奇/奇老师声像卡.nes");
  if (target == "pec9588") return pyramid("pec9588", "pec9588.rom", "Enter", "Digit8");
  if (target == "pec586") return pyramid("pec586", "pec586.rom", "Space", "KeyD");
  if (target == "yuxing") {
    const auto rom = readMachineRom("yuxing_v8.0-c.rom");
    if (rom.empty()) return nullptr;
    auto bench = std::make_unique<RealRomBench>();
    // 开机后先暂停，再按精确的帧数推进，按键落在哪一帧才固定。
    rt::MachineBoot boot;
    boot.machine = "yuxingc";
    boot.rom = rom;
    boot.powerOn = true;
    boot.resume = false;
    bench->runtime->bootMachine(std::move(boot));
    const auto runFrames = [&](std::int64_t frames) { return bench->runtime->startRun({rt::RunUnit::Frames, frames}).get().stopped == "completed"; };
    const auto tapKey = [&](const char* code, std::int64_t hold, std::int64_t gap) {
      bench->runtime->sendInput(hw::KeyInput{code, true});
      runFrames(hold);
      bench->runtime->sendInput(hw::KeyInput{code, false});
      runFrames(gap);
    };
    runFrames(600);
    for (int index = 0; index < 5; ++index) tapKey("ArrowDown", 8, 30);
    tapKey("Enter", 8, 300 + trial);
    return bench;
  }
  return nullptr;
}

TEST(TapeProbe, Run) {
  const std::string mode = envText("EMBER_TAPE_PROBE");
  if (mode.empty()) GTEST_SKIP() << "没有设置 EMBER_TAPE_PROBE";
  const std::string target = envText("EMBER_PROBE_TARGET").empty() ? "plq" : envText("EMBER_PROBE_TARGET");
  const auto tapes = tapeFiles();
  if (mode == "list") {
    // 把编号与文件名写成 UTF-8 文本，供脚本对照
    std::ofstream listing(std::filesystem::temp_directory_path() / "tape-list.txt", std::ios::binary);
    for (std::size_t index = 0; index < tapes.size(); ++index) {
      const auto name = tapes[index].u8string();
      listing << (index + 1) << '\t' << std::string(name.begin(), name.end()) << '\n';
    }
    return;
  }
  const int tapeNumber = std::max(1, std::atoi(envText("EMBER_PROBE_TAPE").c_str()));
  ASSERT_LE(static_cast<std::size_t>(tapeNumber), tapes.size());
  const auto tapePath = tapes[static_cast<std::size_t>(tapeNumber) - 1];
  const auto [firstTrial, trialCount] = envPair("EMBER_PROBE_TRIALS", 0, 1);
  const double seekSeconds = std::atof(envText("EMBER_PROBE_SEEK").c_str());
  const double durationLimit = std::atof(envText("EMBER_PROBE_SECONDS").c_str());
  const auto window = envPair("EMBER_PROBE_WINDOW", 0, 0);
  const double windowFrom = window.first;
  const double windowTo = window.second;
  const bool dump = !envText("EMBER_PROBE_DUMP").empty();
  const std::filesystem::path outDir = std::filesystem::temp_directory_path() / "plq-probe";
  std::filesystem::create_directories(outDir);

  for (int trial = static_cast<int>(firstTrial); trial < static_cast<int>(firstTrial + trialCount); ++trial) {
    auto bench = prepare(target, trial);
    ASSERT_NE(bench, nullptr) << "没有找到 " << target << " 的 ROM 或开机失败";
    ember::infra::media::DiskTapeStore store(nullptr);
    const auto utf8 = tapePath.u8string();
    auto source = store.open(std::string(utf8.begin(), utf8.end()));
    const std::string label = target + "/" + std::to_string(tapeNumber);
    std::string line;
    std::ofstream detail(outDir / ("trial-" + std::to_string(trial) + ".txt"));

    bench->runtime->useMachine([&](hw::Machine& machine) {
      machine.tape()->load(std::move(source), "tape");
      if (seekSeconds > 0) machine.tape()->seek(seekSeconds);
      machine.tape()->play();
      const double endSeconds = durationLimit > 0 ? seekSeconds + durationLimit : 1e9;

      if (mode == "timeline") {
        // 每 8 帧取一次画面，与上一次换页的画面差出一大片像素就记一次换页。
        machine.runFrame();
        const hw::FrameBuffer first = machine.frame();
        std::vector<std::uint32_t> reference(first.pixels.begin(), first.pixels.end());
        int frameIndex = 0;
        int pages = 0;
        while (machine.tape()->mode() == hw::TapeMode::Playing) {
          machine.runFrame();
          ++frameIndex;
          const double seconds = machine.tape()->positionSeconds();
          if (seconds > endSeconds) break;
          if (frameIndex % 8 != 0) continue;
          const hw::FrameBuffer picture = machine.frame();
          const std::size_t changed = differingPixels(reference, picture.pixels);
          if (changed < 6000) continue;
          char item[64];
          std::snprintf(item, sizeof item, " %.1f(%zu)", seconds, changed);
          line += item;
          if (dump) dumpPicture(outDir / (target + "-" + std::to_string(tapeNumber) + "-" + std::to_string(trial) + "-" + std::to_string(pages) + ".ppm"), picture);
          ++pages;
          reference.assign(picture.pixels.begin(), picture.pixels.end());
        }
        line = " pages=" + std::to_string(pages) + ":" + line;
        return;
      }

      // blocks：只对 plq 有效，$40 是装载指针，$42 是脚本指针（离开 $C000 说明数据装好并开始执行）。
      auto* debug = machine.debugger();
      const auto peek16 = [&](std::uint16_t address) {
        std::uint8_t bytes[2]{};
        debug->readMemory("cpu", address, std::span<std::uint8_t>(bytes, 2));
        return static_cast<unsigned>(bytes[0] | (bytes[1] << 8));
      };
      unsigned lastLoad = 0xC000;
      bool interpreting = false;
      std::vector<double> times;
      double attemptStart = 0;
      const auto finish = [&](const char* result, double seconds) {
        const auto count = static_cast<unsigned>(times.size());
        std::vector<std::uint8_t> bytes(count);
        if (count > 0) debug->readMemory("cpu", 0xC000, std::span<std::uint8_t>(bytes.data(), count));
        char head[128];
        std::snprintf(head, sizeof head, "%s %.4f %.4f %u\n", result, attemptStart, seconds, count);
        detail << head;
        for (unsigned index = 0; index < count; ++index) {
          char item[48];
          std::snprintf(item, sizeof item, "%u %.5f %02X\n", index, times[index], bytes[index]);
          detail << item;
        }
        if (count > 8 || std::string(result) == "OK") {
          char brief[64];
          std::snprintf(brief, sizeof brief, " %s@%.1f(%u)", result, seconds, count);
          line += brief;
        }
        times.clear();
      };
      std::uint32_t recorder = 0;
      bool recording = false;
      while (machine.tape()->mode() == hw::TapeMode::Playing) {
        if (recording) machine.runFrame();
        else machine.run(11168);
        const unsigned load = peek16(0x40);
        const bool nowInterpreting = peek16(0x42) != 0xC000;
        const double seconds = machine.tape()->positionSeconds();
        if (seconds > endSeconds) break;
        if (windowTo > 0 && !recording && seconds > windowFrom && seconds < windowFrom + 0.1) {
          // 记录程序每次判决磁带长短时的计数与门限（$70-$77）
          hw::RecorderSpec spec;
          spec.kind = hw::RecorderKind::Call;
          spec.address = 0xF2FB;
          spec.ranges = {{0x70, 8}};
          spec.maxLines = 200000;
          recorder = debug->startRecorder(spec);
          recording = true;
        }
        if (recording && seconds > windowTo) {
          const auto output = debug->stopRecorder(recorder);
          recording = false;
          std::ofstream calls(outDir / ("calls-" + std::to_string(trial) + ".txt"));
          for (const auto& text : output.lines) calls << text << "\n";
        }
        if (!interpreting && !nowInterpreting) {
          if (load > lastLoad && load - 0xC000 < 0x2000) {
            if (times.empty()) attemptStart = seconds;
            while (times.size() < load - 0xC000) times.push_back(seconds);
          } else if (load == 0xC000 && lastLoad != 0xC0FF && !times.empty()) {
            finish("FAIL", seconds);
          }
        }
        if (nowInterpreting && !interpreting) finish("OK", seconds);
        interpreting = nowInterpreting;
        lastLoad = load;
      }
    });
    std::printf("trial %d [%s]:%s\n", trial, label.c_str(), line.c_str());
    std::fflush(stdout);
  }
}

}  // namespace
