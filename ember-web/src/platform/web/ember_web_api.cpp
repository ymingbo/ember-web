/*
 * ------------------------------------------------------------------------
 * 名称：ember_web_api.cpp
 * 说明：Ember FC 模拟器 WebAssembly C API 实现：
 *       支持 FC 卡带模式（iNES + mapper 插件）和学习机模式
 *       （裕兴 / 小霸王 / 步步高 / 金字塔等整机机型）。
 *       完整外设支持：键盘、鼠标、软驱、打印机、磁带机。
 * ------------------------------------------------------------------------
 */

#include "platform/web/ember_web_api.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include "bootstrap/hardware/hardware-catalog.hpp"
#include "bootstrap/hardware/mapper-circuit-catalog.hpp"
#include "bootstrap/machines/fc/fc.hpp"
#include "bootstrap/machines/yuxing/yuxing.hpp"
#include "bootstrap/machines/machine-catalog.hpp"
#include "contracts/cartridges/cartridge-loader.hpp"
#include "contracts/hardware/machine.hpp"
#include "contracts/hardware/printer-output.hpp"
#include "contracts/mappers/mapper-cartridge.hpp"
#include "contracts/mappers/mapper-factory.hpp"
#include "infra/mappers/plugin-registry.hpp"
#include "logic/cartridges/ines-cartridge-loader.hpp"
#include "logic/cartridges/ines-parser.hpp"
#include "logic/hardware/tape-deck/tape-deck.hpp"
#include "shared/errors/core-error.hpp"

namespace {

// ------------------------------------------------------------------
// Web 版打印机输出：捕获最后一页，供 JS 端读取
// ------------------------------------------------------------------
class WebPrinterOutput final : public ember::contracts::hardware::PrinterOutput {
 public:
  void outputPage(ember::contracts::hardware::PrintedPage page) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!page.continued) ++pagesOutput_;
    lastPage_ = std::move(page);
    ++pageRevision_;
  }

  [[nodiscard]] uint64_t pagesOutput() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pagesOutput_;
  }

  [[nodiscard]] uint64_t pageRevision() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pageRevision_;
  }

  [[nodiscard]] const ember::contracts::hardware::PrintedPage* lastPage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastPage_.rows.empty() ? nullptr : &lastPage_;
  }

  /* 用户选的打印机型号与纸张。核心在模拟线程上读（attached() 用 model() 判断有没有纸），
     界面在主线程写，所以用原子量，不加锁。
     默认九针窄行 —— FC 学习机最常见的打印配置，开机即可打印。 */
  [[nodiscard]] ember::contracts::hardware::PrinterModel model() const override {
    return model_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] ember::contracts::hardware::PrinterPaper paper() const override {
    return paper_.load(std::memory_order_relaxed);
  }

  void setModel(ember::contracts::hardware::PrinterModel model) {
    model_.store(model, std::memory_order_relaxed);
  }
  void setPaper(ember::contracts::hardware::PrinterPaper paper) {
    paper_.store(paper, std::memory_order_relaxed);
  }

 private:
  mutable std::mutex mutex_;
  ember::contracts::hardware::PrintedPage lastPage_;
  uint64_t pagesOutput_{0};
  uint64_t pageRevision_{0};
  std::atomic<ember::contracts::hardware::PrinterModel> model_{
      ember::contracts::hardware::PrinterModel::NinePin};
  std::atomic<ember::contracts::hardware::PrinterPaper> paper_{
      ember::contracts::hardware::PrinterPaper::Narrow};
};

// ------------------------------------------------------------------
// Web 版磁带数据源：从内存向量读取
// ------------------------------------------------------------------
class VectorTapeSource final : public ember::contracts::hardware::TapeSource {
 public:
  explicit VectorTapeSource(std::vector<std::int16_t> samples)
      : samples_(std::move(samples)) {}

  std::size_t read(std::int16_t* interleaved, std::size_t frames) override {
    const auto count = std::min(frames, samples_.size() - position_);
    for (std::size_t i = 0; i < count; ++i) {
      interleaved[i * 2] = interleaved[i * 2 + 1] = samples_[position_++];
    }
    return count;
  }

  void rewind() override { position_ = 0; }

  void seek(std::uint64_t frame) override {
    position_ = std::min<std::uint64_t>(frame, samples_.size());
  }

  [[nodiscard]] double durationSeconds() const override {
    return static_cast<double>(samples_.size()) / SAMPLE_RATE;
  }

  [[nodiscard]] bool stereo() const override { return false; }

 private:
  std::vector<std::int16_t> samples_;
  std::size_t position_{0};
};

struct WebTapeRecording {
  std::vector<std::int16_t> samples;
  bool finished{false};
};

class WebTapeSink final : public ember::contracts::hardware::TapeSink {
 public:
  explicit WebTapeSink(std::shared_ptr<WebTapeRecording> recording)
      : recording_(std::move(recording)) {}

  void write(const std::int16_t* samples, std::size_t count) override {
    if (count != 0) recording_->samples.insert(recording_->samples.end(), samples, samples + count);
  }
  void finish() override { recording_->finished = true; }

 private:
  std::shared_ptr<WebTapeRecording> recording_;
};

class RecordedTapeSource final : public ember::contracts::hardware::TapeSource {
 public:
  explicit RecordedTapeSource(std::shared_ptr<const WebTapeRecording> recording)
      : recording_(std::move(recording)) {}

  std::size_t read(std::int16_t* interleaved, std::size_t frames) override {
    const auto& samples = recording_->samples;
    const auto count = std::min(frames, samples.size() * RESAMPLE_RATIO - position_);
    for (std::size_t i = 0; i < count; ++i, ++position_) {
      const auto index = position_ / RESAMPLE_RATIO;
      const auto fraction = static_cast<int>(position_ % RESAMPLE_RATIO);
      const auto first = static_cast<int>(samples[index]);
      const auto next = static_cast<int>(samples[std::min(index + 1, samples.size() - 1)]);
      interleaved[i * 2] = interleaved[i * 2 + 1] =
          static_cast<std::int16_t>(first + (next - first) * fraction / RESAMPLE_RATIO);
    }
    return count;
  }

  void rewind() override { position_ = 0; }
  void seek(std::uint64_t frame) override {
    position_ = std::min<std::uint64_t>(frame, recording_->samples.size() * RESAMPLE_RATIO);
  }
  [[nodiscard]] double durationSeconds() const override {
    return static_cast<double>(recording_->samples.size()) / ember::contracts::hardware::TapeSink::SAMPLE_RATE;
  }
  [[nodiscard]] bool stereo() const override { return false; }

 private:
  static constexpr int RESAMPLE_RATIO = SAMPLE_RATE / ember::contracts::hardware::TapeSink::SAMPLE_RATE;
  static_assert(SAMPLE_RATE == RESAMPLE_RATIO * ember::contracts::hardware::TapeSink::SAMPLE_RATE);
  std::shared_ptr<const WebTapeRecording> recording_;
  std::size_t position_{0};
};

}  // namespace

/**
 * 模拟器实例：支持两种模式——
 *   1. FC 卡带模式：FcMachine + iNES 卡带装载器 + mapper 插件注册表
 *   2. 学习机模式：MachineCatalog 创建的整机机型（ROM 在主板上）
 */
struct EmberEmulator {
  /** 主机实例（基类指针，FC 或学习机）。 */
  std::unique_ptr<ember::contracts::hardware::Machine> machine;

  // ---- FC 卡带模式专用 ----
  std::shared_ptr<ember::infra::mappers::PluginRegistry> plugins;
  std::unique_ptr<ember::contracts::cartridges::CartridgeLoader> loader;
  std::unique_ptr<ember::contracts::mappers::MapperCartridge> cartridge;

  // ---- 学习机模式专用 ----
  /** 设备目录（上游 0.6.0 起 MachineCatalog 需要）：插件与主机共用的设备登记表。 */
  std::shared_ptr<const ember::contracts::hardware::HardwareCatalog> hardwareCatalog;
  std::unique_ptr<ember::bootstrap::MachineCatalog> machineCatalog;

  // ---- 外设 ----
  /** 打印机输出接收器（Web 版）。 */
  std::shared_ptr<WebPrinterOutput> printerOutput;
  std::shared_ptr<WebTapeRecording> tapeRecording;

  /** 音频采样缓冲（复用）。 */
  std::vector<float> audioBuffer;
  /** 最后一条错误消息。 */
  std::string lastError;
  bool paused{false};
  uint64_t frameCount{0};
  bool isLearningMachine{false};
};

// ============================================================================
// 内部辅助
// ============================================================================

namespace {

template <typename F>
int catchAll(EmberEmulator* emu, F&& fn) {
  try {
    fn();
    return 0;
  } catch (const ember::shared::CoreError& e) {
    emu->lastError = std::string("CoreError: ") + e.what() + " (" + std::string(e.code()) + ")";
    return 1;
  } catch (const std::exception& e) {
    emu->lastError = std::string("Exception: ") + e.what();
    return 2;
  } catch (...) {
    emu->lastError = "Unknown error";
    return 3;
  }
}

std::string detectMachineType(const ember::contracts::mappers::CartridgeDescription& desc) {
  const auto mapper = desc.mapper;
  const auto prgSize = desc.prgSize;

  if (mapper == 169 && prgSize >= 1024 * 1024) return "yuxing98";
  if (mapper == 168 && prgSize >= 1024 * 1024) return "sb97";
  if (mapper == 171) {
    if (prgSize <= 128 * 1024) return "bbg1";
    if (prgSize <= 512 * 1024) return "sb2000";
    return "bbg98";
  }
  if (mapper == 179 && prgSize <= 512 * 1024) return "pec9588";
  return "fc";
}

}  // namespace

// ============================================================================
// C API 实现
// ============================================================================

extern "C" {

EmberEmulator* ember_create(void) {
  auto* emu = new (std::nothrow) EmberEmulator();
  if (!emu) return nullptr;

  try {
    // 打印机输出接收器（学习机模式用，FC 模式也不影响）
    emu->printerOutput = std::make_shared<WebPrinterOutput>();

    // FC 卡带模式：mapper 插件注册表
    /* 设备目录要在插件注册表之前建好：插件清单里的 hardware 按它检查设备类型与选项，
       为空时声明了设备的插件（如 mapper 167 的 keyboard-subor）根本无法安装。
       与上面 MachineCatalog 用的是同一份实例，保证插件声明与主机装配看到同一张登记表。 */
    emu->hardwareCatalog = std::make_shared<ember::bootstrap::hardware::StandardHardwareCatalog>();
    ember::infra::mappers::PluginRegistryOptions options;
    options.bundledDirectory = "/plugins";
    options.userDirectory = "";
    options.hosts.hosts = {"fc"};
    options.circuits = std::make_shared<ember::bootstrap::hardware::StandardCircuitCatalog>();
    options.devices = emu->hardwareCatalog;
    options.errors = nullptr;
    options.events = nullptr;
    emu->plugins = std::make_shared<ember::infra::mappers::PluginRegistry>(std::move(options));
    emu->loader = std::make_unique<ember::logic::cartridges::InesCartridgeLoader>(emu->plugins);

    // 学习机模式：主机型号目录
    /* 上游 0.6.0 起 MachineCatalog 的第一个参数是设备目录（HardwareCatalog）：
       带卡槽的主机按卡带清单声明的硬件创建设备。
       这里复用上面插件注册表已经建好的那一份，不要重复创建 —— 两个目录实例一旦分开，
       插件声明里认识的设备和主机装配时创建的就可能对不上。 */
    emu->machineCatalog = std::make_unique<ember::bootstrap::MachineCatalog>(
        emu->hardwareCatalog, emu->printerOutput, nullptr);

    return emu;
  } catch (const std::exception& e) {
    emu->lastError = std::string("Failed to create emulator: ") + e.what();
    return emu;
  } catch (...) {
    emu->lastError = "Failed to create emulator: unknown error";
    return emu;
  }
}

void ember_destroy(EmberEmulator* emu) {
  if (!emu) return;
  if (emu->machine && emu->machine->isPoweredOn()) {
    try { emu->machine->powerOff(); } catch (...) {}
  }
  if (emu->cartridge && emu->machine && !emu->isLearningMachine) {
    try { emu->machine->cartridgeSlot().eject(); } catch (...) {}
  }
  emu->cartridge.reset();
  emu->machine.reset();
  emu->loader.reset();
  emu->plugins.reset();
  emu->machineCatalog.reset();
  emu->printerOutput.reset();
  delete emu;
}

void* ember_alloc(size_t size) {
  if (size == 0) return nullptr;
  return std::malloc(size);
}

void ember_free(void* ptr) {
  if (!ptr) return;
  std::free(ptr);
}

/*
 * 按机型名直接装载裸 ROM。
 *
 * 为什么需要这个接口：学习机固件（上游 ember/roms/*.bin）是**裸 PRG 数据**，
 * 没有 iNES 头，所以既没有 mapper 号也没有 PRG 大小，parseInes 会直接拒绝。
 * 实测 6 个机型的 .bin 开头字节各不相同，不存在可供识别的共同魔数，
 * 也就是说裸 ROM 无法自描述机型 —— 只能由调用方明确告知。
 *
 * 学习机分支本来就不需要 iNES 头（它要的只是 prg+chr 拼起来的整块 ROM），
 * 所以这里跳过 parseInes，直接把整份数据交给 MachineCatalog。
 * 机型名必须是 machine-catalog 认识的名字，非法名字由 createWithRom 抛错。
 * ROM 大小是否合法由各机型自己的构造函数校验（例如裕兴要求 1MB）。
 */
int ember_load_rom_as_machine(EmberEmulator* emu, const uint8_t* data, size_t size, const char* machineName) {
  if (!emu || !data || size == 0 || machineName == nullptr || machineName[0] == '\0') {
    if (emu) emu->lastError = "Invalid parameters";
    return -1;
  }

  return catchAll(emu, [&]() {
    if (emu->machine && emu->machine->isPoweredOn()) {
      emu->machine->powerOff();
    }
    if (emu->cartridge && emu->machine && !emu->isLearningMachine) {
      emu->machine->cartridgeSlot().eject();
      emu->cartridge.reset();
    }
    emu->machine.reset();
    emu->isLearningMachine = false;

    // 整份文件就是 ROM 本体，不做 iNES 解析
    std::vector<std::uint8_t> rom(data, data + size);
    emu->machine = emu->machineCatalog->createWithRom(machineName, std::move(rom));
    emu->isLearningMachine = true;
    emu->cartridge.reset();

    emu->frameCount = 0;
    emu->paused = false;
  });
}

int ember_load_rom(EmberEmulator* emu, const uint8_t* data, size_t size) {
  if (!emu || !data || size == 0) {
    if (emu) emu->lastError = "Invalid parameters";
    return -1;
  }

  return catchAll(emu, [&]() {
    if (emu->machine && emu->machine->isPoweredOn()) {
      emu->machine->powerOff();
    }
    if (emu->cartridge && emu->machine && !emu->isLearningMachine) {
      emu->machine->cartridgeSlot().eject();
      emu->cartridge.reset();
    }
    emu->machine.reset();
    emu->isLearningMachine = false;

    std::span<const uint8_t> fileSpan(data, size);
    auto image = ember::logic::cartridges::parseInes(fileSpan);
    const std::string machineType = detectMachineType(image.description);

    if (machineType == "fc") {
      // ---- FC 卡带模式 ----
      /* 上游 0.6.0 起主机要带着设备目录装配：卡带清单声明的键盘、鼠标、打印机等外设
         由主机按声明创建，主机没有设备目录时这些声明一律作废（表现为 hasKeyboard()
         恒为 false，学习卡的矩阵键盘完全没反应）。
         所以这里不再直接 new FcMachine —— 改用 MachineCatalog 的 create("fc")，
         它会把设备目录、磁带机、打印机输出都接到主机上，与上游 SimulationRuntime
         里的装配顺序保持一致（见 logic/runtime/simulation-runtime.cpp 的 insertCartridge）。 */
      auto plan = emu->loader->plan(fileSpan);
      auto hardware = plan.match.hardware;
      // 与上游自动制式一致：卡带插件声明优先，否则使用 NES 文件头。
      if (hardware.region == ember::contracts::hardware::Region::Ntsc) {
        hardware.region = plan.image.description.region;
      }
      emu->machine = emu->machineCatalog->create("fc", hardware.region);
      emu->isLearningMachine = false;

      /* 顺序不能反：先 applyCartridgeHardware 让主机建好卡带声明的设备并打开输入口，
         再由 assemble 创建 mapper 芯片 —— mapper 芯片构造时要按标识去主机上取那些设备，
         取不到会抛「声明的设备 … 在主机上不存在」。 */
      emu->machine->applyCartridgeHardware(hardware);
      emu->cartridge = emu->loader->assemble(
          plan,
          emu->machine->cartridgeIrq(),
          *emu->machine
      );
      emu->machine->cartridgeSlot().insert(*emu->cartridge);

      /*
       * 小霸王学习卡的矩阵键盘直接接上，不等卡带写 $4016=$05 再惰性接入。
       *
       * 惰性接入看似更"智能"，但卡带首次写 $405 之前的所有按键都会被算作
       * 还没接键盘，而且一旦接上就不会再退回手柄选通状态，容易把普通手柄的
       * $4016 选通信号也吃掉。按 mapper 号一次接好，行为可预期。
       *
       * 见过的小霸王学习卡 mapper：167（SuporV40、英语词霸）、241（Edu）、15（SuporV20）。
       */
      /* 上游 0.6.0 起，卡带的外设改由插件清单声明，核心按声明创建设备 ——
         Fcmachine 上的 connectSuborKeyboard 已被删除。
         mapper 167 的键盘声明写在 plugins/subor166/manifest.json 的
         hardware.ports（device: keyboard-subor）里，加载时会随清单自动装上，
         这里不需要也不会再由代码手动接键盘。
         mapper 241（Edu）与 15（SuporV20）的键盘声明同样写在各自的插件清单里。 */
    } else {
      // ---- 学习机模式 ----
      std::vector<std::uint8_t> rom;
      rom.reserve(image.prg.size() + image.chr.size());
      rom.insert(rom.end(), image.prg.begin(), image.prg.end());
      rom.insert(rom.end(), image.chr.begin(), image.chr.end());

      emu->machine = emu->machineCatalog->createWithRom(machineType, std::move(rom));
      emu->isLearningMachine = true;
      emu->cartridge.reset();
    }

    emu->frameCount = 0;
    emu->paused = false;
  });
}

void ember_power_on(EmberEmulator* emu) {
  if (!emu || !emu->machine) return;
  catchAll(emu, [&]() {
    if (!emu->machine->isPoweredOn()) emu->machine->powerOn();
    emu->paused = false;
  });
}

void ember_power_off(EmberEmulator* emu) {
  if (!emu || !emu->machine) return;
  catchAll(emu, [&]() {
    if (emu->machine->isPoweredOn()) emu->machine->powerOff();
    emu->paused = false;
  });
}

/* 清掉键盘和手柄的按压状态。

   手柄口数量各机型不同：裕兴、FC、金字塔和 SB-2000 有两个，其余只有一个。
   以前固定清 0 和 1，遇到只有一个口的机型会抛 hardware.portNotFound，
   而异常在 catchAll 里被吞掉 —— 复位因此被跳过，看起来就是「复位没反应」。
   这里按 padPortCount 只清真实存在的口，并且每一步各自兜住异常，
   保证清输入失败也不会挡住后面的复位。 */
static void clearInput(EmberEmulator* emu) {
  try {
    emu->machine->releaseKeys();
  } catch (const ember::shared::CoreError&) {
  }
  const unsigned ports = emu->machine->padPortCount();
  for (unsigned port = 0; port < ports; ++port) {
    try {
      emu->machine->setButtons(port, 0);
    } catch (const ember::shared::CoreError&) {
    }
  }
}

void ember_release_input(EmberEmulator* emu) {
  if (!emu || !emu->machine) return;
  catchAll(emu, [&]() { clearInput(emu); });
}

void ember_reset(EmberEmulator* emu) {
  if (!emu || !emu->machine) return;
  catchAll(emu, [&]() {
    if (!emu->machine->isPoweredOn()) return;
    clearInput(emu);
    emu->machine->softReset();
  });
}

void ember_pause(EmberEmulator* emu) { if (emu) emu->paused = true; }
void ember_resume(EmberEmulator* emu) { if (emu) emu->paused = false; }

int ember_is_running(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->isPoweredOn() && !emu->paused ? 1 : 0;
}

int ember_is_powered_on(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->isPoweredOn() ? 1 : 0;
}

uint64_t ember_run_frame(EmberEmulator* emu) {
  if (!emu || !emu->machine || !emu->machine->isPoweredOn() || emu->paused) return 0;
  uint64_t result = 0;
  catchAll(emu, [&]() {
    emu->machine->runFrame();
    emu->frameCount++;
    result = emu->frameCount;
    if (emu->cartridge && !emu->isLearningMachine) {
      auto failure = emu->cartridge->failure();
      if (failure.has_value()) {
        emu->lastError = "Mapper script error: " + failure->message +
                         " (" + failure->code + ")";
        emu->paused = true;
      }
    }
  });
  return result;
}

const uint8_t* ember_get_framebuffer(EmberEmulator* emu) {
  if (!emu || !emu->machine) return nullptr;
  auto fb = emu->machine->frame();
  return reinterpret_cast<const uint8_t*>(fb.pixels.data());
}

size_t ember_copy_framebuffer(EmberEmulator* emu, uint8_t* out, size_t max_bytes) {
  if (!emu || !emu->machine || !out) return 0;
  auto fb = emu->machine->frame();
  const size_t needed = fb.pixels.size_bytes();
  if (needed == 0 || needed > max_bytes) return 0;
  std::memcpy(out, fb.pixels.data(), needed);
  return needed;
}

uint32_t ember_get_frame_width(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->frame().width;
}

uint32_t ember_get_frame_height(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->frame().height;
}

void ember_set_controller1(EmberEmulator* emu, uint8_t buttons) {
  if (!emu || !emu->machine) return;
  emu->machine->setButtons(0, buttons);
}

void ember_set_controller2(EmberEmulator* emu, uint8_t buttons) {
  if (!emu || !emu->machine) return;
  emu->machine->setButtons(1, buttons);
}

int ember_get_audio_samples(EmberEmulator* emu, float* out_samples, int max_samples) {
  if (!emu || !emu->machine || !out_samples || max_samples <= 0) return 0;
  int count = 0;
  catchAll(emu, [&]() {
    emu->audioBuffer.clear();
    emu->machine->takeAudio(emu->audioBuffer);
    count = static_cast<int>(std::min(emu->audioBuffer.size(), static_cast<size_t>(max_samples)));
    if (count > 0) {
      std::memcpy(out_samples, emu->audioBuffer.data(), count * sizeof(float));
    }
  });
  return count;
}

int ember_get_audio_sample_rate(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return static_cast<int>(emu->machine->audioSampleRate());
}

double ember_get_fps(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0.0;
  return emu->machine->framesPerSecond();
}

const char* ember_get_error(EmberEmulator* emu) {
  if (!emu) return nullptr;
  return emu->lastError.empty() ? nullptr : emu->lastError.c_str();
}

// ============================================================================
// 键盘
// ============================================================================

int ember_send_key(EmberEmulator* emu, const char* code, int down) {
  if (!emu || !emu->machine || !code) return -1;
  return catchAll(emu, [&]() {
    ember::contracts::hardware::KeyInput key;
    key.code = code;
    key.down = down != 0;
    emu->machine->input(ember::contracts::hardware::InputEvent{key});
  });
}

int ember_has_keyboard(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->keyboardIsMachineInput() ? 1 : 0;
}

// ============================================================================
// 鼠标
// ============================================================================

int ember_send_mouse(EmberEmulator* emu, int kind, double x, double y,
                     double dx, double dy, uint8_t buttons, double wheel) {
  if (!emu || !emu->machine) return -1;
  return catchAll(emu, [&]() {
    ember::contracts::hardware::MouseInput mouse;
    using MK = ember::contracts::hardware::MouseKind;
    switch (kind) {
      case EMBER_MOUSE_DOWN:  mouse.kind = MK::Down; break;
      case EMBER_MOUSE_UP:    mouse.kind = MK::Up; break;
      case EMBER_MOUSE_WHEEL: mouse.kind = MK::Wheel; break;
      case EMBER_MOUSE_LEAVE: mouse.kind = MK::Leave; break;
      default:                mouse.kind = MK::Move; break;
    }
    mouse.x = x;
    mouse.y = y;
    /* 【Web 移植补丁】x = -1 是 Web 端约定的「本轮没有绝对坐标」哨兵值：
       捕获了 Pointer Lock 时前端只报位移（movementX/movementY），拿不到页面坐标。
       这里把它翻译成 hasPointer —— 核心侧只看这个标志，
       不去猜 x/y 的数值（上游默认值就是 0，画面左上角 (0,0) 又是合法坐标，数值分不开）。 */
    mouse.hasPointer = (x >= 0 && y >= 0);
    mouse.packetMotion = true;
    mouse.dx = dx;
    mouse.dy = dy;
    mouse.buttons = buttons;
    mouse.wheel = wheel;
    emu->machine->input(ember::contracts::hardware::InputEvent{mouse});
  });
}

int ember_has_yuxing_modem(EmberEmulator* emu) {
  return emu && dynamic_cast<ember::bootstrap::YuxingMachine*>(emu->machine.get()) != nullptr;
}

void ember_modem_enable(EmberEmulator* emu, int enabled) {
  auto* machine = emu ? dynamic_cast<ember::bootstrap::YuxingMachine*>(emu->machine.get()) : nullptr;
  if (machine) machine->modemPort().enable(enabled != 0);
}

int ember_modem_take_sent(EmberEmulator* emu) {
  auto* machine = emu ? dynamic_cast<ember::bootstrap::YuxingMachine*>(emu->machine.get()) : nullptr;
  return machine ? machine->modemPort().takeSent() : -1;
}

int ember_modem_receive(EmberEmulator* emu, uint8_t value) {
  auto* machine = emu ? dynamic_cast<ember::bootstrap::YuxingMachine*>(emu->machine.get()) : nullptr;
  return machine && machine->modemPort().receive(value);
}

int ember_modem_receive_call(EmberEmulator* emu, const uint8_t* data, size_t size) {
  auto* machine = emu ? dynamic_cast<ember::bootstrap::YuxingMachine*>(emu->machine.get()) : nullptr;
  return machine && machine->modemPort().receiveCall(data, size);
}

int ember_has_mouse(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->hasMouse() ? 1 : 0;
}

// ============================================================================
// 存档与读档
// ============================================================================

/* 存档：把主机与卡带的可变状态写成一个字节块，堆上分配后返回指针，大小写进 outSize。
   调用方用完要用 ember_free 释放。失败返回 nullptr，错误在 ember_get_error 里。 */
uint8_t* ember_save_state(EmberEmulator* emu, size_t* outSize) {
  if (!emu || !emu->machine || !outSize) return nullptr;
  *outSize = 0;
  std::vector<std::uint8_t>* holder = nullptr;
  const int rc = catchAll(emu, [&]() {
    holder = new std::vector<std::uint8_t>(emu->machine->saveState());
  });
  if (rc != 0 || holder == nullptr) return nullptr;
  const size_t size = holder->size();
  auto* raw = new uint8_t[size == 0 ? 1 : size];
  std::copy(holder->begin(), holder->end(), raw);
  delete holder;
  *outSize = size;
  return raw;
}

/* 读档：把 ember_save_state 写出的字节块恢复到主机。成功返回 1，失败返回 0。 */
int ember_load_state(EmberEmulator* emu, const uint8_t* data, size_t size) {
  if (!emu || !emu->machine || !data || size == 0) return 0;
  const int rc = catchAll(emu, [&]() {
    emu->machine->loadState(std::span<const std::uint8_t>(data, size));
  });
  return rc == 0 ? 1 : 0;
}

// ============================================================================
// 软驱
// ============================================================================

unsigned ember_floppy_drive_count(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->floppyDriveCount();
}

int ember_floppy_insert(EmberEmulator* emu, unsigned index,
                        const uint8_t* data, size_t size,
                        int write_protected, const char* name) {
  if (!emu || !emu->machine || !data || size == 0) return -1;
  auto* drive = emu->machine->floppyDrive(index);
  if (!drive) return -2;
  return catchAll(emu, [&]() {
    std::vector<std::uint8_t> image(data, data + size);
    drive->insertImage(std::move(image), write_protected != 0,
                       name ? std::string(name) : std::string());
  });
}

int ember_floppy_write_blank(EmberEmulator* emu, unsigned index, const uint8_t* data, size_t size) {
  if (!emu || !emu->machine || !data || size != 1474560) return -1;
  auto* drive = emu->machine->floppyDrive(index);
  if (!drive || !drive->inserted() || drive->writeProtected() || drive->motorRunning() || drive->modified()) return -2;
  const auto& image = drive->image();
  if (image.size() != size || !std::all_of(image.begin(), image.end(), [](uint8_t byte) { return byte == 0; })) return -3;
  return catchAll(emu, [&]() {
    // The complete download is staged outside the drive. One synchronous host
    // write invalidates FDC caches and marks the disk dirty for export.
    drive->writeFromHost(0, std::span<const uint8_t>(data, size));
    if (!std::equal(image.begin(), image.end(), data)) throw std::runtime_error("软盘写入校验失败");
  });
}

int ember_floppy_eject(EmberEmulator* emu, unsigned index) {
  if (!emu || !emu->machine) return -1;
  auto* drive = emu->machine->floppyDrive(index);
  if (!drive) return -2;
  drive->ejectImage();
  return 0;
}

int ember_floppy_inserted(EmberEmulator* emu, unsigned index) {
  if (!emu || !emu->machine) return 0;
  auto* drive = emu->machine->floppyDrive(index);
  return drive && drive->inserted() ? 1 : 0;
}

int ember_floppy_motor_running(EmberEmulator* emu, unsigned index) {
  if (!emu || !emu->machine) return 0;
  auto* drive = emu->machine->floppyDrive(index);
  if (!drive) return 0;
  return drive->motorRunning() ? 1 : 0;
}

int ember_floppy_modified(EmberEmulator* emu, unsigned index) {
  if (!emu || !emu->machine) return 0;
  auto* drive = emu->machine->floppyDrive(index);
  return drive && drive->modified() ? 1 : 0;
}

const uint8_t* ember_floppy_get_image(EmberEmulator* emu, unsigned index, size_t* out_size) {
  if (!emu || !emu->machine || !out_size) return nullptr;
  auto* drive = emu->machine->floppyDrive(index);
  if (!drive || !drive->inserted()) {
    *out_size = 0;
    return nullptr;
  }
  const auto& img = drive->image();
  *out_size = img.size();
  return img.data();
}

int ember_floppy_set_write_protected(EmberEmulator* emu, unsigned index, int protect) {
  if (!emu || !emu->machine) return -1;
  auto* drive = emu->machine->floppyDrive(index);
  if (!drive) return -2;
  drive->setWriteProtected(protect != 0);
  return 0;
}

int ember_floppy_write_protected(EmberEmulator* emu, unsigned index) {
  if (!emu || !emu->machine) return 0;
  auto* drive = emu->machine->floppyDrive(index);
  if (!drive) return 0;
  return drive->writeProtected() ? 1 : 0;
}

// ============================================================================
// 打印机
// ============================================================================

int ember_has_printer(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->printer() != nullptr ? 1 : 0;
}

uint64_t ember_printer_pages_output(EmberEmulator* emu) {
  if (!emu || !emu->printerOutput) return 0;
  return emu->printerOutput->pagesOutput();
}

uint64_t ember_printer_page_revision(EmberEmulator* emu) {
  if (!emu || !emu->printerOutput) return 0;
  return emu->printerOutput->pageRevision();
}

const uint8_t* ember_printer_get_last_page(EmberEmulator* emu,
                                           unsigned* out_width,
                                           unsigned* out_height,
                                           size_t* out_size) {
  if (!emu || !emu->printerOutput || !out_width || !out_height || !out_size) return nullptr;
  auto* page = emu->printerOutput->lastPage();
  if (!page) {
    *out_width = 0;
    *out_height = 0;
    *out_size = 0;
    return nullptr;
  }
  *out_width = page->width;
  *out_height = page->height;
  *out_size = page->rows.size();
  return page->rows.data();
}

/* PrinterControl 的三个查询与退纸：都走 machine->printer()，
   没有打印机的机型返回空指针，统一按「无内容 / 无动作」处理。 */
int ember_printer_page_has_content(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  auto* control = emu->machine->printer();
  return control != nullptr && control->pageHasContent() ? 1 : 0;
}

int ember_printer_page_saved(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  auto* control = emu->machine->printer();
  return control != nullptr && control->pageSaved() ? 1 : 0;
}

uint32_t ember_printer_activity(EmberEmulator* emu) {
  auto* printer = emu && emu->machine ? emu->machine->printer() : nullptr;
  return printer ? printer->printActivity() : 0;
}

uint32_t ember_floppy_writes(EmberEmulator* emu, unsigned index) {
  auto* drive = emu && emu->machine ? emu->machine->floppyDrive(index) : nullptr;
  return drive ? drive->writeActivity() : 0;
}

int ember_printer_head_offset(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  auto* control = emu->machine->printer();
  return control != nullptr ? control->headOffsetPixels() : 0;
}

void ember_printer_flush_page(EmberEmulator* emu) {
  if (!emu || !emu->machine) return;
  auto* control = emu->machine->printer();
  if (control != nullptr) control->flushPage();
}

/* 型号与纸张存在 WebPrinterOutput 里（核心经 model()/paper() 读），
   不是存在机型上 —— 机型只持有 PrinterControl，改不了这两个值。 */
int ember_printer_get_model(EmberEmulator* emu) {
  if (!emu || !emu->printerOutput) return 0;
  return static_cast<int>(emu->printerOutput->model());
}

void ember_printer_set_model(EmberEmulator* emu, int model) {
  if (!emu || !emu->printerOutput) return;
  if (model < 0 || model > 2) return;
  emu->printerOutput->setModel(static_cast<ember::contracts::hardware::PrinterModel>(model));
}

int ember_printer_get_paper(EmberEmulator* emu) {
  if (!emu || !emu->printerOutput) return 0;
  return static_cast<int>(emu->printerOutput->paper());
}

void ember_printer_set_paper(EmberEmulator* emu, int paper) {
  if (!emu || !emu->printerOutput) return;
  if (paper < 0 || paper > 1) return;
  emu->printerOutput->setPaper(static_cast<ember::contracts::hardware::PrinterPaper>(paper));
}

// ============================================================================
// 磁带机
// ============================================================================

int ember_has_tape(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  return emu->machine->tape() != nullptr ? 1 : 0;
}

int ember_tape_load(EmberEmulator* emu, const uint8_t* data, size_t size) {
  if (!emu || !emu->machine || !data || size < sizeof(int16_t) || size % sizeof(int16_t) != 0) return -1;
  auto* tape = emu->machine->tape();
  if (!tape) return -2;
  if (ember_tape_is_recording(emu)) return -1;
  return catchAll(emu, [&]() {
    // 数据按 96kHz 单声道 16 位 PCM 读取。
    const size_t sampleBytes = size - (size % 2);
    const size_t frameCount = sampleBytes / 2;  // 先假设单声道
    std::vector<std::int16_t> samples(frameCount);
    std::memcpy(samples.data(), data, sampleBytes);
    auto source = std::make_unique<VectorTapeSource>(std::move(samples));
    tape->load(std::move(source), "web-tape");
  });
}

int ember_tape_play(EmberEmulator* emu) {
  if (!emu || !emu->machine || !emu->machine->tape() || !emu->machine->tape()->loaded()) return -1;
  return catchAll(emu, [&]() { emu->machine->tape()->play(); });
}

int ember_tape_record(EmberEmulator* emu) {
  using ember::contracts::hardware::TapeMode;
  if (!emu || !emu->machine || !emu->machine->tape()) return -1;
  auto* tape = emu->machine->tape();
  if (tape->mode() == TapeMode::Recording) return -1;
  return catchAll(emu, [&]() {
    auto recording = std::make_shared<WebTapeRecording>();
    tape->record(std::make_unique<WebTapeSink>(recording), "web-recording");
    if (tape->mode() != TapeMode::Recording) throw std::runtime_error("无法开始磁带录音");
    emu->tapeRecording = std::move(recording);
  });
}

int ember_tape_stop(EmberEmulator* emu) {
  using ember::contracts::hardware::TapeMode;
  if (!emu || !emu->machine || !emu->machine->tape()) return -1;
  return catchAll(emu, [&]() {
    auto* tape = emu->machine->tape();
    const bool recording = tape->mode() == TapeMode::Recording;
    tape->stop();
    if (recording && emu->tapeRecording && !emu->tapeRecording->samples.empty()) {
      tape->load(std::make_unique<RecordedTapeSource>(emu->tapeRecording), "web-recording");
    }
  });
}

int ember_tape_is_loaded(EmberEmulator* emu) {
  return emu && emu->machine && emu->machine->tape() && emu->machine->tape()->loaded();
}

int ember_tape_is_recording(EmberEmulator* emu) {
  using ember::contracts::hardware::TapeMode;
  return emu && emu->machine && emu->machine->tape() && emu->machine->tape()->mode() == TapeMode::Recording;
}

const int16_t* ember_tape_get_recording(EmberEmulator* emu, size_t* out_samples) {
  if (!out_samples) return nullptr;
  *out_samples = 0;
  if (!emu || !emu->tapeRecording || !emu->tapeRecording->finished) return nullptr;
  const auto& samples = emu->tapeRecording->samples;
  *out_samples = samples.size();
  return samples.empty() ? nullptr : samples.data();
}

unsigned ember_tape_recording_rate() { return ember::contracts::hardware::TapeSink::SAMPLE_RATE; }

/* 秒转毫秒。上限卡在 INT_MAX，避免超长磁带的乘法溢出成负数。 */
static int toMilliseconds(double seconds) {
  if (!(seconds > 0.0)) return 0;
  const double milliseconds = seconds * 1000.0;
  return milliseconds >= 2147483647.0 ? 2147483647 : static_cast<int>(milliseconds);
}

void ember_tape_rewind(EmberEmulator* emu) {
  if (!emu || !emu->machine) return;
  auto* tape = emu->machine->tape();
  if (tape && tape->loaded()) {
    tape->seek(0.0);
  }
}

int ember_tape_position(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  auto* tape = emu->machine->tape();
  if (!tape || !tape->loaded()) return 0;
  /* 返回毫秒。网页端用它算卷轴的圈数和两侧带卷的直径，避免各机型自己猜。 */
  return toMilliseconds(tape->positionSeconds());
}

int ember_tape_duration(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  auto* tape = emu->machine->tape();
  if (!tape || !tape->loaded()) return 0;
  /* 返回毫秒；来源报告不出时长时为 0，网页端据此只转卷轴、不收缩带卷。 */
  return toMilliseconds(tape->durationSeconds());
}

int ember_tape_is_playing(EmberEmulator* emu) {
  if (!emu || !emu->machine) return 0;
  auto* tape = emu->machine->tape();
  if (!tape) return 0;
  using TM = ember::contracts::hardware::TapeMode;
  return tape->mode() == TM::Playing ? 1 : 0;
}

}  // extern "C"
