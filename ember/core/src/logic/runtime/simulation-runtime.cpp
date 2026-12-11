/*
 * ------------------------------------------------------------------------
 * 名称：simulation-runtime.cpp
 * 说明：运行服务的实现：模拟线程、命令队列、电源与复位、暂停与继续、帧输出与状态事件。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/runtime/simulation-runtime.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <future>
#include <string>
#include <type_traits>
#include <utility>

#include "contracts/hardware/hardware-error.hpp"
#include "contracts/runtime/runtime-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::logic::runtime {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace hw = contracts::hardware;
namespace rt = contracts::runtime;

namespace {

/** 落后于帧节拍超过这么多帧时放弃追赶，重新对齐（如机器休眠之后）。 */
constexpr int MAX_LAG_FRAMES = 5;
/** 开机与复位后遮黑的帧数：中华学习机冷启动要到第 8 帧才清完屏。 */
constexpr int kStartupMaskFrames = 12;
/** 软复位时按住的键在复位后继续按住的帧数：让固件在复位程序里读到。 */
constexpr int kHeldKeyFrames = 30;
/** 不透明的黑色像素（内存顺序 R、G、B、A）。 */
constexpr std::uint32_t kOpaqueBlack = 0xFF000000U;
/** 最多同时保留的存档个数（每个存档约 0.5 MB）。 */
constexpr std::size_t kMaxSavedStates = 32;
/** 按周期、指令、扫描线授权时，每小块运行的最大量，块之间处理命令与发布画面。 */
constexpr std::int64_t kChunkCycles = 20000;
constexpr std::int64_t kChunkInstructions = 5000;
constexpr std::int64_t kChunkScanlines = 64;

/** 8 位十六进制（大写），与插件管理里的写法一致。 */
std::string hex8(std::uint32_t value) {
  static constexpr char DIGITS[] = "0123456789ABCDEF";
  std::string text(8, '0');
  for (int index = 7; index >= 0; --index, value >>= 4) text[static_cast<std::size_t>(index)] = DIGITS[value & 0xFU];
  return text;
}

/** 卡带描述：文件头、插件与存储区清单。 */
rt::CartridgeSummary makeSummary(const rt::CartridgeInsertion& insertion, const std::vector<contracts::mappers::StorageSummary>& storage) {
  const auto& description = insertion.image.description;
  rt::CartridgeSummary summary;
  summary.path = insertion.source;
  summary.mapper = description.mapper;
  summary.variant = description.variant;
  summary.prgSize = static_cast<std::int64_t>(description.prgSize);
  summary.chrSize = static_cast<std::int64_t>(description.chrSize);
  summary.mirroring = std::string(contracts::mappers::mirroringName(description.mirroring));
  summary.battery = description.battery;
  summary.crc32Prg = hex8(description.crc32Prg);
  summary.crc32All = hex8(description.crc32All);
  summary.pluginId = insertion.match.pluginId;
  summary.pluginName = insertion.match.pluginName;
  summary.pluginVersion = insertion.match.version;
  summary.host = insertion.match.host;
  summary.devices = insertion.match.devices;
  for (const auto& item : storage) {
    summary.storage.push_back({item.id, item.kind == hw::StorageKind::Rom ? "rom" : "ram", static_cast<std::int64_t>(item.size), item.battery});
  }
  return summary;
}

/** 制式在状态与设置里的名称。 */
const char* regionName(hw::Region region) {
  switch (region) {
    case hw::Region::Pal:
      return "pal";
    case hw::Region::Dendy:
      return "dendy";
    case hw::Region::Ntsc:
      break;
  }
  return "ntsc";
}

/** 手动选的制式的名字：auto 是空值，ntsc、pal、dendy 是制式；其他的名字返回 false。 */
bool parseRegionSetting(const std::string& name, std::optional<hw::Region>& setting) {
  setting.reset();
  if (name == "auto") return true;
  if (name == "ntsc") setting = hw::Region::Ntsc;
  else if (name == "pal") setting = hw::Region::Pal;
  else if (name == "dendy") setting = hw::Region::Dendy;
  return setting.has_value();
}

}  /* namespace */

SimulationRuntime::SimulationRuntime(SimulationRuntimeOptions options) : options_(std::move(options)) {
  snapshot_.power = "off";
  snapshot_.mode = "paused";
  snapshot_.speed = speedPercent_;
  snapshot_.maxSpeed = maxSpeed_;
  snapshot_.colorSwitchOn = colorSwitch_;
  snapshot_.regionSetting = "auto";
  thread_ = std::thread([this] { threadMain(); });
}

SimulationRuntime::~SimulationRuntime() { stop(); }

void SimulationRuntime::stop() {
  std::call_once(stopOnce_, [this] {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    /* 线程已结束：排队中的命令以取消完成，等待它们的调用方得到 core.unavailable。 */
    std::deque<Command> rest;
    {
      std::lock_guard lock(mutex_);
      rest.swap(commands_);
    }
    for (auto& command : rest) command(true);
    /* 正在进行的授权运行以 interrupted 结束，等待它的调用方才不会永远阻塞。 */
    finishRun("interrupted");
    /* 卡带先于主机销毁，卡槽先拔出卡带。 */
    if (machine_ != nullptr) machine_->cartridgeSlot().eject();
    cartridge_.reset();
    machine_.reset();
  });
}

/* ---------------------------------------------------------------- 命令队列 */

void SimulationRuntime::post(Command command) {
  {
    std::lock_guard lock(mutex_);
    if (stopping_) throw shared::CoreError(shared::ERROR_UNAVAILABLE, tr("核心正在停止"));
    commands_.push_back(std::move(command));
  }
  wake_.notify_one();
}

template <typename Function>
auto SimulationRuntime::submit(Function function) -> std::invoke_result_t<Function&> {
  using Result = std::invoke_result_t<Function&>;
  auto promise = std::make_shared<std::promise<Result>>();
  auto future = promise->get_future();
  post([promise, function = std::move(function)](bool cancelled) mutable {
    if (cancelled) {
      promise->set_exception(std::make_exception_ptr(shared::CoreError(shared::ERROR_UNAVAILABLE, tr("核心正在停止"))));
      return;
    }
    try {
      if constexpr (std::is_void_v<Result>) {
        function();
        promise->set_value();
      } else {
        promise->set_value(function());
      }
    } catch (...) {
      promise->set_exception(std::current_exception());
    }
  });
  return future.get();
}

void SimulationRuntime::runPending(std::unique_lock<std::mutex>& lock) {
  while (!commands_.empty()) {
    auto command = std::move(commands_.front());
    commands_.pop_front();
    lock.unlock();
    command(false);
    checkCartridge();
    lock.lock();
  }
}

void SimulationRuntime::threadMain() {
  /*
   * 帧节拍晚了会让声音缓冲被抽空，
   * 所以模拟线程启动时调用选项里的钩子（提高优先级），返回值持有到线程结束。
   */
  const std::shared_ptr<void> threadScope = options_.threadScope ? options_.threadScope() : nullptr;
  std::unique_lock lock(mutex_);
  Clock::time_point next = Clock::now();
  for (;;) {
    runPending(lock);
    if (stopping_) return;
    if (!running()) {
      wake_.wait(lock, [this] { return stopping_ || !commands_.empty(); });
      resync_ = true;
      continue;
    }
    if (resync_) {
      next = Clock::now();
      resync_ = false;
    }
    lock.unlock();
    if (run_.has_value() && run_->unit != rt::RunUnit::Frames) runQuotaChunk();
    else runFrame();
    lock.lock();
    /* 机型可以在运行中换制式（如邦谷的软盘游戏），帧节拍每帧按主机现在的帧率取。 */
    updateFramePeriod();
    /* 授权运行与不限速不等帧节拍，跑完一帧马上跑下一帧（命令在循环开头处理）。 */
    if (run_.has_value() || maxSpeed_) continue;
    if (framePeriod_.count() <= 0) continue;
    const auto period = framePeriod_ * 100 / speedPercent_;
    next += period;
    const auto now = Clock::now();
    if (now - next > period * MAX_LAG_FRAMES) {
      next = now;
    } else {
      /*
       * 休眠中收到命令就处理，处理完接着睡到帧节拍；命令不能让下一帧提前开始，
       * 否则连续的输入（如鼠标移动）会让机器与声音加速。
       */
      while (!stopping_ && !resync_ && !run_.has_value() && !maxSpeed_ && running() && Clock::now() < next) {
        wake_.wait_until(lock, next, [this] { return stopping_ || !commands_.empty(); });
        runPending(lock);
      }
    }
  }
}

/* ---------------------------------------------------------------- 运行（模拟线程） */

bool SimulationRuntime::powered() const { return machine_ != nullptr && machine_->isPoweredOn(); }

rt::RuntimeState SimulationRuntime::state() const {
  rt::RuntimeState result;
  result.power = powered() ? "on" : "off";
  result.mode = running() ? "running" : "paused";
  return result;
}

void SimulationRuntime::startMachine(bool resume) {
  /* 上电与硬复位会把帧号与周期数清零，正在进行的授权运行先结束。 */
  finishRun("interrupted");
  releaseHeldKeys();
  machine_->powerOn();
  notifyMachineHook();
  resetMovie();
  if (inputHook_ != nullptr) inputHook_->machineChanged();
  cursorTracker_.reset();
  /* 上电与硬复位时清空声音缓冲，不让旧的采样接在新的后面。 */
  if (options_.audio != nullptr) options_.audio->flush();
  frame_ = 0;
  failureReported_ = false;
  running_ = resume;
  resync_ = true;
  maskFramesLeft_ = hideStartupFrames_.load(std::memory_order_relaxed) ? kStartupMaskFrames : 0;
}

void SimulationRuntime::stopMachine() {
  releaseHeldKeys();
  machine_->powerOff();
  resetMovie();
  if (inputHook_ != nullptr) inputHook_->machineChanged();
  running_ = false;
}

bool SimulationRuntime::refreshMachineRom() {
  if (machine_ == nullptr || cartridge_ != nullptr || machineRomFixed_ || !machineRomSource_) return false;
  auto latest = machineRomSource_(host_);
  if (!latest || latest->rom == machineRom_) return false;
  /* 先装配好新的主机，失败时原主机不变。 */
  auto machine = options_.machines->createWithRom(host_, latest->rom, machineOptions_);
  finishRun("interrupted");
  machine_ = std::move(machine);
  states_.clear();
  ++machineSerial_;
  audioCapture_.reset();
  resetMovie();
  updateFramePeriod();
  machine_->connectFamilyKeyboard(familyKeyboard_);
  machine_->setColorSwitch(colorSwitch_);
  if (inputHook_ != nullptr) inputHook_->machineChanged();
  machineRom_ = std::move(latest->rom);
  romLabel_ = latest->label;
  notifyMachineHook();
  return true;
}

void SimulationRuntime::collectAudio() {
  const bool play = options_.audio != nullptr && !run_.has_value() && normalSpeed();
  if (!play && !audioCapture_.has_value()) return;
  machine_->takeAudio(audioBuffer_);
  if (audioCapture_.has_value() && !audioCapture_->truncated) {
    const std::size_t room = audioCaptureLimit_ > audioCapture_->samples.size() ? audioCaptureLimit_ - audioCapture_->samples.size() : 0;
    const std::size_t count = std::min(room, audioBuffer_.size());
    audioCapture_->samples.insert(audioCapture_->samples.end(), audioBuffer_.begin(), audioBuffer_.begin() + static_cast<std::ptrdiff_t>(count));
    if (count < audioBuffer_.size()) audioCapture_->truncated = true;
  }
  /* 采样率与声音输出不同时不输出（目前所有主机型号都是 48000 赫兹，不会发生）。 */
  if (play && !audioBuffer_.empty() && machine_->audioSampleRate() == options_.audio->sampleRate()) options_.audio->write(audioBuffer_);
}

void SimulationRuntime::updateFramePeriod() {
  const double rate = options_.framesPerSecond < 0 && machine_ != nullptr ? machine_->framesPerSecond() : options_.framesPerSecond;
  framePeriod_ = rate > 0 ? std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(1.0 / rate)) : std::chrono::nanoseconds{0};
}

void SimulationRuntime::syncAudio() {
  if (options_.audio == nullptr) return;
  /*
   * 运行中才播放；暂停、断电、出错时淡出到静音，
   * 继续时清掉过时的采样再淡入；授权运行与不是 100% 的速度不播放。
   */
  const bool playing = running() && !run_.has_value() && normalSpeed();
  if (playing == audioPlaying_) return;
  audioPlaying_ = playing;
  options_.audio->setPlaying(playing);
}

void SimulationRuntime::publishState(const char* reason) {
  const auto current = state();
  options_.events->publish(rt::RUNTIME_STATE_CHANGED_EVENT, nlohmann::json(rt::RuntimeStateChangedData{current.power, current.mode, reason}));
}

void SimulationRuntime::publishSnapshot() {
  syncAudio();
  rt::RuntimeStatusResult snapshot;
  const auto current = state();
  snapshot.power = current.power;
  snapshot.mode = current.mode;
  if (machine_ != nullptr) {
    snapshot.machine = host_;
    if (!romLabel_.empty()) snapshot.romLabel = romLabel_;
    snapshot.cycles = static_cast<std::int64_t>(machine_->cpuRegisters().cycles);
  }
  snapshot.cartridge = summary_;
  snapshot.frame = static_cast<std::int64_t>(frame_);
  snapshot.speed = speedPercent_;
  snapshot.maxSpeed = maxSpeed_;
  mouse_ = mouseAvailable();
  snapshot.mouse = mouse_;
  keyboard_ = machine_ != nullptr && machine_->keyboardIsMachineInput();
  snapshot.keyboard = keyboard_;
  snapshot.colorSwitch = machine_ != nullptr && machine_->hasColorSwitch();
  snapshot.colorSwitchOn = colorSwitch_;
  if (machine_ != nullptr) {
    if (const auto fixed = machine_->fixedRegion()) {
      snapshot.region = regionName(*fixed);
      snapshot.regionFixed = true;
    } else if (cartridge_ != nullptr) {
      snapshot.region = regionName(region_);
    }
  }
  snapshot.regionSetting = regionOverride_.has_value() ? regionName(*regionOverride_) : "auto";
  if (machine_ != nullptr) snapshot.stateSupported = machine_->supportsState();
  padOccupancies_ = machine_ != nullptr ? machine_->padOccupancies() : std::vector<hw::PadOccupancy>{};
  for (const hw::PadOccupancy& occupancy : padOccupancies_) {
    snapshot.padOccupants.push_back(rt::PadOccupant{static_cast<std::int64_t>(occupancy.pad), occupancy.occupant == hw::PadOccupant::Printer ? "printer" : "mouse"});
  }
  std::lock_guard lock(snapshotMutex_);
  snapshot_ = std::move(snapshot);
}

void SimulationRuntime::refreshInputDevices() {
  const bool mouseBefore = mouse_;
  const bool keyboardBefore = keyboard_;
  const std::vector<hw::PadOccupancy> occupanciesBefore = padOccupancies_;
  publishSnapshot();
  if (mouse_ != mouseBefore || keyboard_ != keyboardBefore || padOccupancies_ != occupanciesBefore) publishState("inputChanged");
}

void SimulationRuntime::releaseHeldKeys() {
  heldKeyFramesLeft_ = 0;
  if (machine_ != nullptr) {
    for (const std::string& code : heldKeys_) machine_->input(hw::KeyInput{code, false});
  }
  heldKeys_.clear();
}

bool SimulationRuntime::mouseAvailable() const {
  if (machine_ == nullptr) return false;
  if (machine_->hasMouse()) return true;
  if (!summary_.has_value()) return false;
  const auto& devices = summary_->devices;
  return std::find(devices.begin(), devices.end(), "mouse") != devices.end();
}

void SimulationRuntime::reportFailure(const std::string& module, const std::string& code, const std::string& message) {
  finishRun("error");
  running_ = false;
  failureReported_ = true;
  options_.errors->write({module, code, message, {{"frame", frame_}}});
  options_.events->publish(rt::RUNTIME_ERROR_EVENT, nlohmann::json(rt::RuntimeErrorData{module, code, message}));
  publishState("error");
  publishSnapshot();
}

void SimulationRuntime::checkCartridge() {
  if (cartridge_ == nullptr || failureReported_) return;
  if (const auto failure = cartridge_->failure()) reportFailure("mappers", failure->code, failure->message);
}

void SimulationRuntime::runFrame() {
  try {
    machine_->runFrame();
  } catch (const shared::CoreError& error) {
    reportFailure("hardware", error.code(), error.what());
    return;
  } catch (const std::exception& error) {
    options_.errors->write({"runtime", std::string(shared::ERROR_INTERNAL), error.what(), {{"frame", frame_}}});
    reportFailure("runtime", std::string(shared::ERROR_INTERNAL), tr("模拟器内部错误，详情已写入日志"));
    return;
  }
  if (hw::MachineDebugger* debugger = machine_->debugger()) {
    if (const auto hit = debugger->takeBreakpointHit()) {
      handleBreakpoint(*hit);
      return;
    }
  }
  ++frame_;
  if (heldKeyFramesLeft_ > 0 && --heldKeyFramesLeft_ == 0) releaseHeldKeys();
  if (inputHook_ != nullptr) inputHook_->frameCompleted(*machine_);
  const hw::FrameBuffer picture = machine_->frame();
  if (picture.width > 0 && picture.height > 0) publishPicture(picture);
  collectAudio();
  /*
   * 运行中机器的输入设备变了（学习机进入 FC 兼容模式后没有鼠标、
   * 设备占用或让出手柄口）：通知界面重新读取状态。
   */
  refreshInputDevices();
  notifyFrameHook();
  advanceMovie();
  notifyObserver();
  const auto interval = frameEventInterval_.load(std::memory_order_relaxed);
  if (interval > 0 && frame_ % interval == 0) {
    const auto registers = machine_->cpuRegisters();
    options_.events->publish(rt::RUNTIME_FRAME_EVENT, nlohmann::json(rt::RuntimeFrameData{static_cast<std::int64_t>(frame_), static_cast<std::int64_t>(registers.cycles), registers.pc}));
  }
  checkCartridge();
  if (run_.has_value() && --run_->remaining <= 0) {
    finishRun("completed");
    running_ = false;
    publishState("runEnded");
    publishSnapshot();
  }
}

void SimulationRuntime::handleBreakpoint(const hw::BreakpointHit& hit) {
  finishRun("breakpoint");
  running_ = false;
  const hw::CpuRegisters registers = machine_->cpuRegisters();
  rt::RuntimeBreakpointHitData data;
  data.id = hit.id;
  data.kind = hw::breakpointKindName(hit.kind);
  data.address = hit.address;
  if (hit.kind == hw::BreakpointKind::Read || hit.kind == hw::BreakpointKind::Write) data.value = hit.value;
  data.pc = registers.pc;
  data.a = registers.a;
  data.x = registers.x;
  data.y = registers.y;
  data.sp = registers.sp;
  data.status = registers.status;
  options_.events->publish(rt::RUNTIME_BREAKPOINT_HIT_EVENT, nlohmann::json(data));
  publishState("breakpoint");
  publishSnapshot();
  notifyObserver();
}

void SimulationRuntime::finishRun(const char* stopped) {
  if (!run_.has_value()) return;
  rt::RunOutcome outcome;
  outcome.frames = run_->unit == rt::RunUnit::Frames ? run_->total - run_->remaining : static_cast<std::int64_t>(frame_ - run_->startFrame);
  if (run_->unit != rt::RunUnit::Frames) outcome.instructions = run_->instructions;
  const auto cycles = machine_ == nullptr ? 0 : machine_->cpuRegisters().cycles;
  outcome.cycles = cycles > run_->startCycles ? static_cast<std::int64_t>(cycles - run_->startCycles) : 0;
  outcome.stopped = stopped;
  const auto promise = run_->promise;
  run_.reset();
  promise->set_value(outcome);
  options_.events->publish(rt::RUNTIME_RUN_FINISHED_EVENT, nlohmann::json(rt::RuntimeRunFinishedData{outcome.frames, outcome.cycles, outcome.stopped}));
}

/* ---------------------------------------------------------------- 对外接口 */

rt::RuntimeStatusResult SimulationRuntime::status() const {
  std::lock_guard lock(snapshotMutex_);
  return snapshot_;
}

std::optional<rt::CartridgeSummary> SimulationRuntime::cartridge() const {
  std::lock_guard lock(snapshotMutex_);
  return snapshot_.cartridge;
}

rt::RuntimeState SimulationRuntime::powerOn(bool resume) {
  return submit([this, resume] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带，无法上电"));
    refreshMachineRom();
    startMachine(resume);
    publishState("powerOn");
    publishSnapshot();
    return state();
  });
}

rt::RuntimeState SimulationRuntime::powerOff() {
  return submit([this] {
    if (powered()) {
      finishRun("powerOff");
      stopMachine();
      publishState("powerOff");
      publishSnapshot();
    }
    return state();
  });
}

rt::RuntimeState SimulationRuntime::reset(rt::ResetKind kind, const std::vector<std::string>& heldKeys) {
  return submit([this, kind, heldKeys] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带，无法复位"));
    if (kind == rt::ResetKind::Soft) {
      if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电，无法软复位"));
      releaseHeldKeys();
      for (const std::string& code : heldKeys) machine_->input(hw::KeyInput{code, true});
      heldKeys_ = heldKeys;
      heldKeyFramesLeft_ = heldKeys.empty() ? 0 : kHeldKeyFrames;
      machine_->softReset();
      cursorTracker_.reset();
      if (options_.audio != nullptr) options_.audio->flush();
      failureReported_ = false;
      maskFramesLeft_ = hideStartupFrames_.load(std::memory_order_relaxed) ? kStartupMaskFrames : 0;
    } else {
      const bool keepRunning = running();
      /* 换了新主机时它还没有通电，不用断电。 */
      if (!refreshMachineRom()) stopMachine();
      startMachine(keepRunning);
    }
    publishState("reset");
    publishSnapshot();
    return state();
  });
}

rt::RuntimeState SimulationRuntime::pause() {
  return submit([this] {
    if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电，无法暂停"));
    finishRun("interrupted");
    if (running_) {
      running_ = false;
      publishState("pause");
      publishSnapshot();
    }
    return state();
  });
}

rt::RuntimeState SimulationRuntime::resume() {
  return submit([this] {
    if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电，无法继续运行"));
    /* 继续运行打断授权运行，模式仍然是运行，改按真实帧率。 */
    if (run_.has_value()) {
      finishRun("interrupted");
      resync_ = true;
      return state();
    }
    if (!running_) {
      running_ = true;
      resync_ = true;
      publishState("resume");
      publishSnapshot();
    }
    return state();
  });
}

rt::CartridgeInsertionResult SimulationRuntime::insertCartridge(rt::CartridgeInsertion insertion) {
  return submit([this, insertion = std::move(insertion)]() mutable { return installCartridge(std::move(insertion)); });
}

hw::Region SimulationRuntime::resolveRegion(const rt::CartridgeInsertion& insertion) const {
  if (regionOverride_.has_value()) return *regionOverride_;
  if (insertion.match.hardware.region != hw::Region::Ntsc) return insertion.match.hardware.region;
  return insertion.image.description.region;
}

rt::CartridgeInsertionResult SimulationRuntime::installCartridge(rt::CartridgeInsertion insertion) {
  /* 先装配好新的主机与卡带，任何一步失败都不影响正在运行的旧主机。 */
  const hw::Region region = resolveRegion(insertion);
  auto machine = options_.machines->create(insertion.match.host, region);
  hw::CartridgeHardware hardware = insertion.match.hardware;
  hardware.region = region;
  machine->applyCartridgeHardware(hardware);
  auto cartridge = options_.mappers->create(insertion.match, insertion.image, machine->cartridgeIrq(), *machine);
  machine->cartridgeSlot().insert(*cartridge);
  auto summary = makeSummary(insertion, cartridge->storageList());

  finishRun("interrupted");
  if (machine_ != nullptr) machine_->cartridgeSlot().eject();
  cartridge_.reset();
  machine_ = std::move(machine);
  cartridge_ = std::move(cartridge);
  region_ = region;
  states_.clear();
  ++machineSerial_;
  audioCapture_.reset();
  resetMovie();
  updateFramePeriod();
  machine_->connectFamilyKeyboard(familyKeyboard_);
  machine_->setColorSwitch(colorSwitch_);
  if (inputHook_ != nullptr) inputHook_->machineChanged();
  summary_ = summary;
  host_ = insertion.match.host;
  romLabel_.clear();
  machineRom_.clear();
  running_ = false;
  failureReported_ = false;
  frame_ = 0;
  notifyMachineHook();
  if (insertion.powerOn) startMachine(insertion.resume);
  lastInsertion_ = std::move(insertion);
  publishState("load");
  publishSnapshot();
  return rt::CartridgeInsertionResult{std::move(summary), state()};
}

void SimulationRuntime::setRegionOverride(std::optional<hw::Region> region) {
  submit([this, region] {
    regionOverride_ = region;
    if (cartridge_ != nullptr && lastInsertion_.has_value() && resolveRegion(*lastInsertion_) != region_) {
      rt::CartridgeInsertion insertion = *lastInsertion_;
      insertion.powerOn = powered();
      insertion.resume = running();
      installCartridge(std::move(insertion));
      return;
    }
    publishSnapshot();
    publishState("regionChanged");
  });
}

rt::RuntimeState SimulationRuntime::bootMachine(rt::MachineBoot boot) {
  return submit([this, boot = std::move(boot)] {
    /* 先装配好新的主机，失败时不影响正在运行的旧主机。 */
    auto machine = options_.machines->createWithRom(boot.machine, boot.rom, boot.options);
    finishRun("interrupted");
    if (machine_ != nullptr) machine_->cartridgeSlot().eject();
    cartridge_.reset();
    machine_ = std::move(machine);
    states_.clear();
    ++machineSerial_;
    audioCapture_.reset();
    resetMovie();
    updateFramePeriod();
    machine_->connectFamilyKeyboard(familyKeyboard_);
    machine_->setColorSwitch(colorSwitch_);
    if (inputHook_ != nullptr) inputHook_->machineChanged();
    summary_.reset();
    lastInsertion_.reset();
    host_ = boot.machine;
    romLabel_ = boot.romLabel;
    machineRom_ = boot.rom;
    machineRomFixed_ = boot.fixedRom;
    machineOptions_ = boot.options;
    running_ = false;
    failureReported_ = false;
    frame_ = 0;
    notifyMachineHook();
    if (boot.powerOn) startMachine(boot.resume);
    publishState("load");
    publishSnapshot();
    return state();
  });
}

bool SimulationRuntime::useMachine(const std::function<void(hw::Machine&)>& action) {
  return submit([this, &action] {
    if (machine_ == nullptr) return false;
    action(*machine_);
    return true;
  });
}

SimulationRuntime::SavedState SimulationRuntime::captureState() {
  if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带，无法存档"));
  if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电，无法存档"));
  SavedState saved;
  try {
    saved.machine = machine_->saveState();
  } catch (const shared::CoreError& error) {
    if (error.code() == hw::ERROR_STATE_UNSUPPORTED) throw shared::CoreError(rt::ERROR_STATE_UNSUPPORTED, error.what());
    throw;
  }
  saved.frame = frame_;
  /* 经典 FC 的卡带才带制式：整机机型的制式写死。 */
  if (cartridge_ != nullptr && lastInsertion_.has_value() && !machine_->fixedRegion().has_value()) {
    saved.region = regionOverride_.has_value() ? regionName(*regionOverride_) : "auto";
  }
  return saved;
}

void SimulationRuntime::restoreRegion(const std::string& region) {
  std::optional<hw::Region> setting;
  if (!parseRegionSetting(region, setting)) return;
  if (cartridge_ == nullptr || !lastInsertion_.has_value() || setting == regionOverride_) return;
  regionOverride_ = setting;
  if (resolveRegion(*lastInsertion_) == region_) return;
  rt::CartridgeInsertion insertion = *lastInsertion_;
  insertion.powerOn = powered();
  insertion.resume = running();
  installCartridge(std::move(insertion));
}

void SimulationRuntime::saveState(const std::string& name) {
  submit([this, &name] {
    if (machine_ != nullptr && powered() && !states_.contains(name) && states_.size() >= kMaxSavedStates) throw shared::CoreError(rt::ERROR_STATE_LIMIT, trf("存档最多 {maxSavedStates} 个，先用同名覆盖或换卡带清空", {{"maxSavedStates", kMaxSavedStates}}));
    states_[name] = captureState();
    return true;
  });
}

rt::StateData SimulationRuntime::exportState() {
  return submit([this] {
    SavedState saved = captureState();
    return rt::StateData{std::move(saved.machine), saved.frame, std::move(saved.region)};
  });
}

rt::RuntimeState SimulationRuntime::restoreState(const SavedState& saved) {
  finishRun("interrupted");
  releaseHeldKeys();
  restoreRegion(saved.region);
  try {
    machine_->loadState(saved.machine);
  } catch (const shared::CoreError& error) {
    if (error.code() == hw::ERROR_STATE_UNSUPPORTED) throw shared::CoreError(rt::ERROR_STATE_UNSUPPORTED, error.what());
    if (error.code() != hw::ERROR_STATE_CORRUPT) throw;
    /* 读到一半出错，主机的状态不再可信：断电，由调用方重新上电或读另一个存档。 */
    stopMachine();
    publishState("powerOff");
    publishSnapshot();
    throw shared::CoreError(rt::ERROR_STATE_INCOMPATIBLE, error.what());
  }
  frame_ = saved.frame;
  /* 存档里记着的是存档那一刻按着的键（存档快捷键的 Ctrl 就在其中），先全松开，再按回用户现在真正按着的。 */
  machine_->releaseKeys();
  if (keysDownSerial_ != machineSerial_) {
    keysDown_.clear();
    keysDownSerial_ = machineSerial_;
  }
  for (const std::string& code : keysDown_) machine_->input(hw::KeyInput{code, true});
  resetMovie();
  cursorTracker_.reset();
  if (options_.audio != nullptr) options_.audio->flush();
  if (inputHook_ != nullptr) inputHook_->stateRestored(*machine_);
  failureReported_ = false;
  resync_ = true;
  maskFramesLeft_ = 0;
  publishState("loadState");
  publishSnapshot();
  return state();
}

rt::RuntimeState SimulationRuntime::loadState(const std::string& name) {
  return submit([this, &name] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带，无法读档"));
    const auto found = states_.find(name);
    if (found == states_.end()) throw shared::CoreError(rt::ERROR_NO_STATE, trf("没有名为 {name} 的存档", {{"name", name}}));
    const SavedState saved = found->second;
    return restoreState(saved);
  });
}

rt::RuntimeState SimulationRuntime::importState(const rt::StateData& data) {
  return submit([this, &data] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带，无法读档"));
    return restoreState(SavedState{data.machine, data.frame, data.region});
  });
}

void SimulationRuntime::runOnSimulation(const std::function<void()>& action) {
  submit([&action] {
    action();
    return true;
  });
}

rt::RuntimeState SimulationRuntime::ejectCartridge() {
  return submit([this] {
    if (machine_ != nullptr) {
      finishRun("interrupted");
      machine_->cartridgeSlot().eject();
      cartridge_.reset();
      machine_.reset();
      states_.clear();
      ++machineSerial_;
      audioCapture_.reset();
      resetMovie();
      if (inputHook_ != nullptr) inputHook_->machineChanged();
      summary_.reset();
      lastInsertion_.reset();
      host_.clear();
      romLabel_.clear();
      machineRom_.clear();
      running_ = false;
      frame_ = 0;
      failureReported_ = false;
      publishState("eject");
      publishSnapshot();
    }
    return state();
  });
}

void SimulationRuntime::sendInput(hw::InputEvent event) {
  post([this, event = std::move(event)](bool cancelled) {
    if (cancelled || machine_ == nullptr) return;
    recordMovieEvent(rt::MovieEvent{0, false, event, 0, 0});
    deliverInput(event);
  });
}

void SimulationRuntime::deliverInput(const hw::InputEvent& event) {
  if (machine_ == nullptr) return;
  if (inputHook_ != nullptr && inputHook_->handle(event, *machine_)) return;
  if (const auto* mouse = std::get_if<hw::MouseInput>(&event)) noteMouseInput(*mouse);
  /* 游戏手柄只给手柄绑定，不交给主机。 */
  if (!std::holds_alternative<hw::GamepadInput>(event)) machine_->input(event);
  if (const auto* key = std::get_if<hw::KeyInput>(&event)) {
    if (keysDownSerial_ != machineSerial_) {
      keysDown_.clear();
      keysDownSerial_ = machineSerial_;
    }
    if (key->down) keysDown_.insert(key->code);
    else keysDown_.erase(key->code);
  }
  /* 鼠标的接通与断开会改变手柄口的占用，暂停时也要及时通知界面。 */
  if (std::holds_alternative<hw::MouseInput>(event) && machine_->padOccupancies() != padOccupancies_) refreshInputDevices();
}

void SimulationRuntime::recordMovieEvent(rt::MovieEvent event) {
  if (!movie_ || movie_->playing || movie_->data.events.size() >= rt::MOVIE_MAX_EVENTS) return;
  event.frame = frame_ - movie_->baseFrame;
  movie_->data.events.push_back(std::move(event));
}

void SimulationRuntime::advanceMovie() {
  if (!movie_ || !movie_->playing || machine_ == nullptr) return;
  const std::uint64_t relative = frame_ - movie_->baseFrame;
  auto& events = movie_->data.events;
  while (movie_->next < events.size() && events[movie_->next].frame <= relative) {
    const rt::MovieEvent event = events[movie_->next++];
    if (event.pad) {
      if (event.port < machine_->padPortCount()) machine_->setButtons(event.port, event.buttons);
    } else {
      deliverInput(event.input);
    }
  }
  if (relative >= movie_->data.frames && movie_->next >= events.size()) movie_.reset();
}

void SimulationRuntime::resetMovie() { movie_.reset(); }

void SimulationRuntime::startMovieRecording() {
  submit([this] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带"));
    if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电"));
    movie_ = MovieSession{false, frame_, 0, {}};
  });
}

std::optional<rt::MovieData> SimulationRuntime::stopMovieRecording() {
  return submit([this]() -> std::optional<rt::MovieData> {
    if (!movie_ || movie_->playing) return std::nullopt;
    rt::MovieData data = std::move(movie_->data);
    data.frames = frame_ - movie_->baseFrame;
    movie_.reset();
    return data;
  });
}

void SimulationRuntime::startMoviePlayback(rt::MovieData data) {
  submit([this, data = std::move(data)]() mutable {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带"));
    if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电"));
    movie_ = MovieSession{true, frame_, 0, std::move(data)};
    advanceMovie();
  });
}

void SimulationRuntime::stopMoviePlayback() {
  submit([this] {
    if (movie_ && movie_->playing) movie_.reset();
  });
}

rt::MovieStatus SimulationRuntime::movieStatus() {
  return submit([this] {
    rt::MovieStatus status;
    if (!movie_) return status;
    status.mode = movie_->playing ? rt::MovieMode::Playing : rt::MovieMode::Recording;
    status.frame = frame_ - movie_->baseFrame;
    status.events = movie_->data.events.size();
    if (movie_->playing) status.length = movie_->data.frames;
    return status;
  });
}

void SimulationRuntime::setInputHook(std::shared_ptr<rt::InputHook> hook) {
  submit([this, hook = std::move(hook)] { inputHook_ = hook; });
}

void SimulationRuntime::setMachineRomSource(rt::MachineRomSource source) {
  submit([this, source = std::move(source)]() mutable { machineRomSource_ = std::move(source); });
}

void SimulationRuntime::setFamilyKeyboard(bool connected) {
  submit([this, connected] {
    if (familyKeyboard_ == connected) return;
    familyKeyboard_ = connected;
    if (machine_ == nullptr) return;
    machine_->connectFamilyKeyboard(connected);
    /* 键盘归属变了：钩子里按着的键要松开，状态里的键盘归属也要刷新。 */
    if (inputHook_ != nullptr) inputHook_->machineChanged();
    refreshInputDevices();
  });
}

void SimulationRuntime::setColorSwitch(bool on) {
  submit([this, on] {
    colorSwitch_ = on;
    if (machine_ != nullptr) machine_->setColorSwitch(on);
    publishSnapshot();
  });
}

void SimulationRuntime::inputDevicesChanged() {
  submit([this] {
    if (machine_ != nullptr) refreshInputDevices();
  });
}

void SimulationRuntime::setHideStartupFrames(bool hide) { hideStartupFrames_.store(hide, std::memory_order_relaxed); }

void SimulationRuntime::publishPicture(const hw::FrameBuffer& picture) {
  trackMouseCursor();
  const bool cursorLost = cursorTracker_.cursorLost();
  if (maskFramesLeft_ <= 0) {
    options_.frames->publish({picture.width, picture.height, frame_, picture.pixels, cursorLost});
    return;
  }
  --maskFramesLeft_;
  blackFrame_.assign(static_cast<std::size_t>(picture.width) * picture.height, kOpaqueBlack);
  options_.frames->publish({picture.width, picture.height, frame_, blackFrame_, cursorLost});
}

void SimulationRuntime::noteMouseInput(const hw::MouseInput& mouse) {
  if (mouse.kind == hw::MouseKind::Move) cursorTracker_.onMove(mouse);
  else if (mouse.kind == hw::MouseKind::Leave) cursorTracker_.onLeave();
}

void SimulationRuntime::trackMouseCursor() {
  if (machine_.get() != cursorMachine_) {
    cursorTracker_.reset();
    cursorMachine_ = machine_.get();
  }
  hw::MachineDebugger* debugger = machine_ == nullptr ? nullptr : machine_->debugger();
  if (debugger == nullptr || !mouseAvailable()) {
    cursorTracker_.reset();
    return;
  }
  std::array<std::uint8_t, MOUSE_CURSOR_OAM_SIZE> oam{};
  try {
    debugger->readMemory("chip.oam", 0, oam);
  } catch (const std::exception&) {
    cursorTracker_.reset();
    return;
  }
  cursorTracker_.onFrame(oam);
}

void SimulationRuntime::setFrameEventInterval(std::uint32_t frames) { frameEventInterval_.store(frames, std::memory_order_relaxed); }

std::shared_future<rt::RunOutcome> SimulationRuntime::startRun(rt::RunQuota quota) {
  return submit([this, quota] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带，无法运行"));
    if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电，无法运行"));
    if (quota.unit != rt::RunUnit::Frames && machine_->debugger() == nullptr) throw shared::CoreError(rt::ERROR_DEBUG_UNSUPPORTED, tr("当前主机型号不支持按周期、指令、扫描线运行"));
    finishRun("interrupted");
    ActiveRun active;
    active.unit = quota.unit;
    active.total = quota.count;
    active.remaining = quota.count;
    active.startCycles = machine_->cpuRegisters().cycles;
    active.startFrame = frame_;
    active.promise = std::make_shared<std::promise<rt::RunOutcome>>();
    auto future = active.promise->get_future().share();
    run_ = std::move(active);
    const bool wasRunning = running_;
    running_ = true;
    resync_ = true;
    if (!wasRunning) publishState("run");
    publishSnapshot();
    return future;
  });
}

rt::SpeedSetting SimulationRuntime::setSpeed(rt::SpeedSetting speed) {
  return submit([this, speed] {
    const bool wasNormal = normalSpeed();
    speedPercent_ = std::clamp<std::int64_t>(speed.percent, 10, 1000);
    maxSpeed_ = speed.max;
    resync_ = true;
    /* 回到正常速度时丢掉机器在不播放期间留着的采样，不让它们接在新的后面。 */
    if (machine_ != nullptr && !wasNormal && normalSpeed()) machine_->takeAudio(audioBuffer_);
    publishState("speed");
    publishSnapshot();
    return rt::SpeedSetting{speedPercent_, maxSpeed_};
  });
}

void SimulationRuntime::runQuotaChunk() {
  hw::MachineDebugger* debugger = machine_->debugger();
  if (debugger == nullptr) {
    finishRun("error");
    running_ = false;
    return;
  }
  hw::StepUnit unit = hw::StepUnit::Instruction;
  std::int64_t chunk = kChunkInstructions;
  if (run_->unit == rt::RunUnit::Cycles) {
    unit = hw::StepUnit::Cycle;
    chunk = kChunkCycles;
  } else if (run_->unit == rt::RunUnit::Scanlines) {
    unit = hw::StepUnit::Scanline;
    chunk = kChunkScanlines;
  }
  chunk = std::min(chunk, run_->remaining);
  hw::StepResult done;
  try {
    done = debugger->step(unit, static_cast<std::uint64_t>(chunk), true);
  } catch (const shared::CoreError& error) {
    reportFailure("hardware", error.code(), error.what());
    return;
  } catch (const std::exception& error) {
    options_.errors->write({"runtime", std::string(shared::ERROR_INTERNAL), error.what(), {{"frame", frame_}}});
    reportFailure("runtime", std::string(shared::ERROR_INTERNAL), tr("模拟器内部错误，详情已写入日志"));
    return;
  }
  run_->instructions += static_cast<std::int64_t>(done.instructions);
  const auto hit = debugger->takeBreakpointHit();
  /* 命中断点时这一块没有跑完，扫描线数不可知；命中之后运行就结束了，不再用到剩余量。 */
  if (run_->unit == rt::RunUnit::Cycles) run_->remaining -= static_cast<std::int64_t>(done.cycles);
  else if (run_->unit == rt::RunUnit::Instructions) run_->remaining -= static_cast<std::int64_t>(done.instructions);
  else run_->remaining -= chunk;
  frame_ += done.frames;
  if (done.frames > 0) {
    if (heldKeyFramesLeft_ > 0) {
      heldKeyFramesLeft_ -= static_cast<int>(std::min<std::uint64_t>(done.frames, static_cast<std::uint64_t>(heldKeyFramesLeft_)));
      if (heldKeyFramesLeft_ == 0) releaseHeldKeys();
    }
    if (inputHook_ != nullptr) inputHook_->frameCompleted(*machine_);
    const hw::FrameBuffer picture = machine_->frame();
    if (picture.width > 0 && picture.height > 0) publishPicture(picture);
    collectAudio();
  }
  if (hit.has_value()) {
    handleBreakpoint(*hit);
    return;
  }
  publishSnapshot();
  checkCartridge();
  if (done.frames > 0) {
    notifyFrameHook();
    advanceMovie();
  }
  notifyObserver();
  if (run_.has_value() && run_->remaining <= 0) {
    finishRun("completed");
    running_ = false;
    publishState("runEnded");
    publishSnapshot();
  }
}

void SimulationRuntime::cancelRun() {
  submit([this] {
    if (!run_.has_value()) return;
    finishRun("interrupted");
    if (running_) {
      running_ = false;
      publishState("pause");
      publishSnapshot();
    }
  });
}

unsigned SimulationRuntime::padPortCount() {
  return submit([this] { return machine_ == nullptr ? 0U : machine_->padPortCount(); });
}

void SimulationRuntime::setPadButtons(unsigned port, std::uint8_t buttons) {
  submit([this, port, buttons] {
    if (machine_ != nullptr && port < machine_->padPortCount()) {
      recordMovieEvent(rt::MovieEvent{0, true, hw::InputEvent{}, port, buttons});
      machine_->setButtons(port, buttons);
    }
  });
}

rt::FrameImage SimulationRuntime::captureFrame() {
  return submit([this] {
    rt::FrameImage image;
    if (machine_ == nullptr) return image;
    const hw::FrameBuffer picture = machine_->frame();
    if (picture.width == 0 || picture.height == 0) return image;
    image.width = picture.width;
    image.height = picture.height;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(picture.pixels.data());
    image.rgba.assign(bytes, bytes + picture.pixels.size() * sizeof(std::uint32_t));
    return image;
  });
}

rt::StepOutcome SimulationRuntime::step(hw::StepUnit unit, std::int64_t count) {
  return submit([this, unit, count] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带，无法单步"));
    if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电，无法单步"));
    hw::MachineDebugger* debugger = machine_->debugger();
    if (debugger == nullptr) throw shared::CoreError(rt::ERROR_DEBUG_UNSUPPORTED, tr("当前主机型号不支持调试"));
    finishRun("interrupted");
    running_ = false;
    hw::StepResult done;
    try {
      done = debugger->step(unit, static_cast<std::uint64_t>(count));
    } catch (const shared::CoreError& error) {
      reportFailure("hardware", error.code(), error.what());
      throw;
    }
    frame_ += done.frames;
    if (done.frames > 0) {
      const hw::FrameBuffer picture = machine_->frame();
      if (picture.width > 0 && picture.height > 0) publishPicture(picture);
      advanceMovie();
    }
    publishState("step");
    publishSnapshot();
    checkCartridge();
    notifyObserver();
    rt::StepOutcome outcome;
    outcome.instructions = static_cast<std::int64_t>(done.instructions);
    outcome.cycles = static_cast<std::int64_t>(done.cycles);
    outcome.frames = static_cast<std::int64_t>(done.frames);
    outcome.pc = machine_->cpuRegisters().pc;
    outcome.state = state();
    return outcome;
  });
}

void SimulationRuntime::inspect(const std::function<void(rt::DebugContext&)>& action) {
  submit([this, &action] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带"));
    if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电"));
    hw::MachineDebugger* debugger = machine_->debugger();
    if (debugger == nullptr) throw shared::CoreError(rt::ERROR_DEBUG_UNSUPPORTED, tr("当前主机型号不支持调试"));
    rt::DebugContext context = debugContext(*debugger);
    action(context);
    notifyObserver();
  });
}

void SimulationRuntime::setObserver(std::function<void(rt::DebugContext&)> observer) {
  submit([this, &observer] { observer_ = std::move(observer); });
}

void SimulationRuntime::setFrameHook(std::function<void(rt::DebugContext&)> hook) {
  submit([this, &hook] { frameHook_ = std::move(hook); });
}

void SimulationRuntime::setMachineHook(std::function<void(rt::DebugContext&)> hook) {
  submit([this, &hook] { machineHook_ = std::move(hook); });
}

void SimulationRuntime::startAudioCapture(std::uint32_t maxSeconds) {
  submit([this, maxSeconds] {
    if (machine_ == nullptr) throw shared::CoreError(rt::ERROR_NO_CARTRIDGE, tr("还没有装入卡带"));
    if (!powered()) throw shared::CoreError(rt::ERROR_NOT_POWERED, tr("主机没有通电"));
    /* 先取走已经生成的采样，录音从这一刻之后的声音开始。 */
    machine_->takeAudio(audioBuffer_);
    audioCapture_ = rt::AudioCapture{machine_->audioSampleRate(), {}, false};
    audioCaptureLimit_ = static_cast<std::size_t>(machine_->audioSampleRate()) * maxSeconds;
    return true;
  });
}

std::optional<rt::AudioCapture> SimulationRuntime::stopAudioCapture() {
  return submit([this] {
    std::optional<rt::AudioCapture> capture = std::move(audioCapture_);
    audioCapture_.reset();
    return capture;
  });
}

void SimulationRuntime::notifyFrameHook() {
  if (!frameHook_ || machine_ == nullptr || !powered()) return;
  hw::MachineDebugger* debugger = machine_->debugger();
  if (debugger == nullptr) return;
  rt::DebugContext context = debugContext(*debugger);
  try {
    frameHook_(context);
  } catch (const std::exception& error) {
    options_.errors->write({"runtime", std::string(shared::ERROR_INTERNAL), error.what(), {{"frame", frame_}}});
  }
}

void SimulationRuntime::notifyMachineHook() {
  if (!machineHook_ || machine_ == nullptr) return;
  hw::MachineDebugger* debugger = machine_->debugger();
  if (debugger == nullptr) return;
  rt::DebugContext context = debugContext(*debugger);
  try {
    machineHook_(context);
  } catch (const std::exception& error) {
    options_.errors->write({"runtime", std::string(shared::ERROR_INTERNAL), error.what(), {{"frame", frame_}}});
  }
}

rt::DebugContext SimulationRuntime::debugContext(hw::MachineDebugger& debugger) {
  return rt::DebugContext{*machine_, debugger, cartridge_.get(), machineSerial_, host_ + ":" + (summary_.has_value() ? summary_->crc32All : romLabel_)};
}

void SimulationRuntime::notifyObserver() {
  if (!observer_ || machine_ == nullptr || !powered()) return;
  hw::MachineDebugger* debugger = machine_->debugger();
  if (debugger == nullptr) return;
  rt::DebugContext context = debugContext(*debugger);
  try {
    observer_(context);
  } catch (const std::exception& error) {
    options_.errors->write({"runtime", std::string(shared::ERROR_INTERNAL), error.what(), {{"frame", frame_}}});
  }
}

}  /* namespace ember::logic::runtime */
