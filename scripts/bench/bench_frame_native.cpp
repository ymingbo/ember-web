// ---------------------------------------------------------------------------
// 单帧耗时基准（宿主机 x86_64，跑真实裕兴 ROM）
//
// 目的：安卓版「运行卡顿、声音尤其卡」必须先分清是哪一层的问题：
//   A) 核心本身单帧算不完 20ms（50.007Hz 的帧预算）—— 必须做降采样/跳帧
//   B) 核心够快，慢在我们的调度或渲染管线 —— 改 Kotlin 侧
//
// 本机没有安卓设备，只能在宿主机上量。宿主机比手机快，所以这里测出的
// 数字是**下界**：如果这里都超 20ms，手机必然更慢，结论 A 成立。
// ---------------------------------------------------------------------------

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#include "platform/web/ember_web_api.hpp"

int main(int argc, char** argv) {
  const char* romPath = argc > 1 ? argv[1] : "yuxing_v9.2-f.rom";
  const int frames = argc > 2 ? std::atoi(argv[2]) : 600;

  std::ifstream in(romPath, std::ios::binary);
  if (!in) {
    std::printf("ROM 打不开: %s\n", romPath);
    return 1;
  }
  std::vector<uint8_t> rom((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::printf("ROM %s  %zu 字节\n", romPath, rom.size());

  EmberEmulator* emu = ember_create_with_plugin_dir("./ember-plugins");
  if (!emu) {
    std::printf("创建实例失败\n");
    return 1;
  }
  const int code = ember_load_rom_as_machine(emu, rom.data(), rom.size(), "yuxingf");
  if (code != 0) {
    std::printf("装载机型失败 code=%d err=%s\n", code, ember_get_error(emu));
    return 1;
  }
  ember_power_on(emu);
  std::printf("场频 = %.4f Hz\n", ember_get_fps(emu));
  std::printf("音频采样率 = %d Hz\n", ember_get_audio_sample_rate(emu));

  // 帧缓冲提前分配（与安卓端一致：先跑一帧再读尺寸）
  ember_run_frame(emu);
  const uint32_t w = ember_get_frame_width(emu);
  const uint32_t h = ember_get_frame_height(emu);
  std::printf("帧尺寸 = %u x %u\n", w, h);
  std::vector<uint8_t> fb(static_cast<size_t>(w) * h * 4);

  std::vector<float> audio(8192);
  std::vector<double> costs;
  costs.reserve(frames);
  size_t totalSamples = 0;

  double runTotalMs = 0, copyTotalMs = 0, audioTotalMs = 0;
  for (int i = 0; i < frames; ++i) {
    auto t0 = std::chrono::steady_clock::now();
    ember_run_frame(emu);
    auto t1 = std::chrono::steady_clock::now();
    ember_copy_framebuffer(emu, fb.data(), fb.size());
    auto t2 = std::chrono::steady_clock::now();
    const int got = ember_get_audio_samples(emu, audio.data(), static_cast<int>(audio.size()));
    auto t3 = std::chrono::steady_clock::now();
    totalSamples += static_cast<size_t>(got);

    const double runMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    runTotalMs += runMs;
    copyTotalMs += std::chrono::duration<double, std::milli>(t2 - t1).count();
    audioTotalMs += std::chrono::duration<double, std::milli>(t3 - t2).count();
    if (i >= 60) costs.push_back(runMs);  // 跳过启动期
  }

  auto pct = [&](double p) {
    if (costs.empty()) return 0.0;
    std::vector<double> sorted = costs;
    std::sort(sorted.begin(), sorted.end());
    const size_t idx = static_cast<size_t>(p * (sorted.size() - 1));
    return sorted[idx];
  };

  const double avg = runTotalMs / frames;
  std::printf("\n===== 每帧耗时（%d 帧，去掉前 60 帧统计分位）=====\n", frames);
  std::printf("run_frame      平均 %.3f ms   中位 %.3f   p90 %.3f   p99 %.3f   最大 %.3f\n",
              avg, pct(0.50), pct(0.90), pct(0.99), pct(1.0));
  std::printf("copy_framebuffer 平均 %.3f ms\n", copyTotalMs / frames);
  std::printf("get_audio        平均 %.3f ms\n", audioTotalMs / frames);
  std::printf("单帧总预算 %.3f ms（%.3f Hz）\n", 1000.0 / ember_get_fps(emu), ember_get_fps(emu));
  std::printf("音频每帧平均 %.0f 个采样（48kHz 下每帧应为 %.0f）\n",
              static_cast<double>(totalSamples) / frames, 48000.0 / ember_get_fps(emu));
  const double budget = 1000.0 / ember_get_fps(emu);
  std::printf("\n结论：run_frame 平均 %.3f ms vs 预算 %.3f ms → %s\n",
              avg, budget, avg < budget * 0.6 ? "核心有余量，卡顿不在核心" : "核心吃紧/超预算，卡顿主要来自核心");

  ember_power_off(emu);
  ember_destroy(emu);
  return 0;
}
