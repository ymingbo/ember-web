/*
 * ------------------------------------------------------------------------
 * 名称：runtime-service.hpp
 * 说明：runtime 契约：机器的运行服务。电源、复位、暂停与继续，装入与取出卡带，按键输入，运行状态。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：实现由一条模拟线程拥有全部硬件状态（见 docs/01-软件架构设计.md 第 8 节）；
 *       改变硬件状态的方法把命令投递给模拟线程并等它执行完，
 *       所以可以在任意线程调用（不要在模拟线程的回调里调用）；
 *       核心停止后调用抛出 core.unavailable。数据类型由 schema/runtime.schema.json 生成。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "contracts/hardware/input-event.hpp"
#include "contracts/hardware/machine.hpp"
#include "contracts/mappers/cartridge-image.hpp"
#include "contracts/mappers/mapper-cartridge.hpp"
#include "contracts/mappers/mapper-factory.hpp"
#include "contracts/runtime/generated/runtime.hpp"
#include "contracts/runtime/input-hook.hpp"
#include "contracts/runtime/machine-factory.hpp"

namespace ember::contracts::runtime {

/** 复位方式。 */
enum class ResetKind : std::uint8_t {
  /** 只发复位信号，电源、运行模式与存储区保持。 */
  Soft,
  /** 断电后再上电，运行模式保持。 */
  Hard
};

/** 装入卡带的请求。 */
struct CartridgeInsertion {
  /** 卡带映像。 */
  mappers::CartridgeImage image;
  /** 匹配到的插件与要装配的主机型号。 */
  mappers::MapperMatch match;
  /** NES 文件的路径，原样放进运行状态里的卡带描述。 */
  std::string source;
  /** 装入后是否上电。 */
  bool powerOn{true};
  /** 上电后是否直接运行；powerOn 为 false 时无效。 */
  bool resume{true};
};

/** 装入卡带的结果。 */
struct CartridgeInsertionResult {
  CartridgeSummary cartridge;
  RuntimeState state;
};

/** 整机机型开机的请求。 */
struct MachineBoot {
  /** 机型标识，如 sb2000。 */
  std::string machine;
  /** ROM ROM 的内容（不含文件头）。 */
  std::vector<std::uint8_t> rom;
  /** 界面上显示的 ROM 版本，原样放进运行状态。 */
  std::string romLabel;
  /** 装配后是否上电。 */
  bool powerOn{true};
  /** 上电后是否直接运行；powerOn 为 false 时无效。 */
  bool resume{true};
  /** 可选扩展卡配置（哪些卡装上）。 */
  MachineOptions options;
  /** ROM 是否固定：为 true 时通电与硬复位不换用机型保存的 ROM，一直用这次开机给的 ROM。 */
  bool fixedRom{false};
};

/** 整机机型当前设置的 ROM。 */
struct MachineRom {
  /** ROM 的内容（不含文件头）。 */
  std::vector<std::uint8_t> rom;
  /** 界面上显示的 ROM 版本。 */
  std::string label;
};

/** 查询机型当前设置的 ROM；没有设置时返回空。只在模拟线程调用，不要在里面调用运行服务。 */
using MachineRomSource = std::function<std::optional<MachineRom>(const std::string& machine)>;

/** 授权运行的单位。 */
enum class RunUnit : std::uint8_t {
  /** 完成这么多帧。 */
  Frames,
  /** 至少这么多 CPU 周期（指令不被打断）。 */
  Cycles,
  /** 这么多条指令（含随后响应的中断序列）。 */
  Instructions,
  /** PPU 的扫描线推进这么多行。 */
  Scanlines
};

/** 授权运行的授权量。 */
struct RunQuota {
  RunUnit unit{RunUnit::Frames};
  /** 数量，正整数。 */
  std::int64_t count{1};
};

/** 运行速度。 */
struct SpeedSetting {
  /** 相对真实速度的百分比（10 到 1000）。 */
  std::int64_t percent{100};
  /** 为 true 时不限速，percent 保持原值。 */
  bool max{false};
};

/** 一次授权运行（runtime.run）的结果。 */
struct RunOutcome {
  /** 实际运行的帧数。 */
  std::int64_t frames{0};
  /** 实际经过的 CPU 周期数。 */
  std::int64_t cycles{0};
  /** 实际执行的指令条数；只有按周期、指令、扫描线授权时有。 */
  std::optional<std::int64_t> instructions;
  /**
   * 停止原因：completed 运行完授权的帧数；interrupted 被暂停、继续、
   * 复位、换卡带或新的授权运行打断；powerOff 断电；error 运行出错。
   */
  std::string stopped;
};

/** 一次单步（runtime.step）的结果。 */
struct StepOutcome {
  std::int64_t instructions{0};
  std::int64_t cycles{0};
  std::int64_t frames{0};
  /** 停下时的 PC。 */
  std::uint16_t pc{0};
  RuntimeState state;
};

/** 调试访问时，模拟线程交给回调的对象；只在回调里有效。 */
struct DebugContext {
  hardware::Machine& machine;
  hardware::MachineDebugger& debugger;
  /** 插着的卡带；整机机型没有卡带时为空。 */
  mappers::MapperCartridge* cartridge;
  /**
   * 主机序号：装入卡带、整机开机、取出卡带与换用新 ROM 重新装配主机时加一；序号变了说明主机换过。
   */
  std::uint64_t machineSerial;
  /**
   * 主机标识：机型加卡带的 crc32All（整机机型没有卡带时是 ROM 标签），同一个游戏总是同一个标识。
   */
  std::string identity;
};

/** 一帧画面：像素按行从上到下，每像素 4 字节，内存顺序 R、G、B、A；没有画面时宽高为 0。 */
struct FrameImage {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::vector<std::uint8_t> rgba;
};

/**
 * 一份状态的内容：主机与卡带的字节块，存档时的帧号，以及存档时手动选的制式。
 * region 是 auto、ntsc、pal、dendy 之一；整机机型不带制式，为空。
 */
struct StateData {
  std::vector<std::uint8_t> machine;
  std::uint64_t frame{0};
  std::string region;
};

/** 一段录下来的声音：单声道，范围 -1 到 1。 */
struct AudioCapture {
  /** 采样率（赫兹）。 */
  std::uint32_t sampleRate{0};
  std::vector<float> samples;
  /** 因为录满了最长时间而少记了。 */
  bool truncated{false};
};

/** 一段录像里最多的输入记录数，录满后不再记。 */
inline constexpr std::size_t MOVIE_MAX_EVENTS = 2'000'000;

/**
 * 录像里的一条记录：在第 frame 帧完成之后、下一帧开始之前送入机器的一次输入；
 * 帧号从开始录制时算起（开始时为 0）。
 */
struct MovieEvent {
  std::uint64_t frame{0};
  /**
   * true 为直接设置手柄口的按键（port、buttons），false 为键盘、鼠标、游戏手柄的原始事件（input）。
   */
  bool pad{false};
  hardware::InputEvent input;
  unsigned port{0};
  std::uint8_t buttons{0};
};

/** 一段录像：录制期间经过的帧数，以及按帧号升序排列的输入记录。 */
struct MovieData {
  std::uint64_t frames{0};
  std::vector<MovieEvent> events;
};

/** 录像的工作模式。 */
enum class MovieMode : std::uint8_t { Idle, Recording, Playing };

/** 录像现在的状况。 */
struct MovieStatus {
  MovieMode mode{MovieMode::Idle};
  /** 录制或回放已经过的帧数；空闲时为 0。 */
  std::uint64_t frame{0};
  /** 录制时已记的输入记录数，回放时是整段录像的记录数；空闲时为 0。 */
  std::uint64_t events{0};
  /** 回放时整段录像的帧数；其他时候为 0。 */
  std::uint64_t length{0};
};

/** 运行服务。 */
class RuntimeService {
 public:
  virtual ~RuntimeService() = default;

  /** 当前的运行状态；直接读模拟线程最近发布的快照，不经命令队列。 */
  [[nodiscard]] virtual RuntimeStatusResult status() const = 0;

  /** 当前插着的卡带；没有时为空。 */
  [[nodiscard]] virtual std::optional<CartridgeSummary> cartridge() const = 0;

  /**
   * 上电：已通电时等同硬复位；整机机型的 ROM 与设置里的不同时，按设置里的重新装配主机。
   * @param resume 上电后是否直接运行。
   * @throws shared::CoreError runtime.noCartridge。
   */
  virtual RuntimeState powerOn(bool resume) = 0;

  /** 断电；已断电或没有主机时没有效果。 */
  virtual RuntimeState powerOff() = 0;

  /**
   * 复位；硬复位时整机机型的 ROM 与设置里的不同，按设置里的重新装配主机。
   * @param heldKeys 只用于软复位：复位前先按下这些键（物理键位名），复位后再保持 30 帧才松开；硬复位给出时无效。
   * @throws shared::CoreError runtime.noCartridge；软复位时断电为 runtime.notPowered。
   */
  virtual RuntimeState reset(ResetKind kind, const std::vector<std::string>& heldKeys = {}) = 0;

  /** 暂停；已暂停时没有效果。@throws shared::CoreError runtime.notPowered。 */
  virtual RuntimeState pause() = 0;

  /** 继续运行；已在运行时没有效果。@throws shared::CoreError runtime.notPowered。 */
  virtual RuntimeState resume() = 0;

  /**
   * 装配主机并插入卡槽，替换已有的卡带与主机；任何一步失败都不改变已有的主机。
   * @throws shared::CoreError runtime.hostUnsupported，
   *   以及 mappers.notFound、mappers.invalidPackage、mappers.limitExceeded。
   */
  virtual CartridgeInsertionResult insertCartridge(CartridgeInsertion insertion) = 0;

  /** 取出卡带并拆除主机，电源变为断电；没有卡带时没有效果。 */
  virtual RuntimeState ejectCartridge() = 0;

  /**
   * 装配整机机型的主机（没有卡带），替换已有的卡带与主机；任何一步失败都不改变已有的主机。
   * @throws shared::CoreError runtime.hostUnsupported，
   *   以及 hardware.invalidArgument（ROM 大小不对）。
   */
  virtual RuntimeState bootMachine(MachineBoot boot) = 0;

  /**
   * 在模拟线程上用主机做一件事，等它执行完；
   * 不要求通电（用于盘片等与电源无关的操作），回调里的异常原样抛给调用方。
   * @return 有主机并执行了回调返回 true；还没有主机时返回 false。
   */
  virtual bool useMachine(const std::function<void(hardware::Machine&)>& action) = 0;

  /**
   * 存档：把当前主机与卡带的状态存成名为 name 的存档（放在内存里，同名覆盖，最多 32 个）；
   * 装入卡带、整机机型开机、取出卡带与换用新 ROM 重新装配主机时全部存档作废。
   * 经典 FC 与全部整机机型可用，卡带声明了设备或监听磁带时不支持。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered、runtime.stateUnsupported、runtime.stateLimit。
   */
  virtual void saveState(const std::string& name) = 0;

  /**
   * 读档：把名为 name 的存档恢复到主机，正在进行的授权运行被打断；主机处于通电状态（存档时一定通电），
   * 运行与暂停的模式不变，帧号与周期数回到存档时的值，按住的键由存档里的状态决定；
   * 经典 FC 的存档还带着存档时手动选的制式，读档时先设回它，
   * 实际制式因此改变就用同一张卡带重新装配主机（同 setRegionOverride，内存里的存档被清空）。
   * @throws shared::CoreError runtime.noCartridge、runtime.noState、runtime.stateUnsupported、
   *   runtime.stateIncompatible（存档与现在的主机、卡带对不上；读到一半出错时主机已断电）。
   */
  virtual RuntimeState loadState(const std::string& name) = 0;

  /**
   * 把当前主机与卡带的状态导出成一份数据（用来存成文件），不放进内存存档表。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered、runtime.stateUnsupported。
   */
  virtual StateData exportState() = 0;

  /**
   * 把 exportState 导出的数据恢复到主机，效果同 loadState；调用方负责确认数据属于现在的机型与卡带。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered、
   *   runtime.stateUnsupported、runtime.stateIncompatible。
   */
  virtual RuntimeState importState(const StateData& data) = 0;

  /**
   * 在模拟线程上做一件事，等它执行完；不要求有主机（用于磁带机这类独立于主机的设备，
   * 它的状态只在模拟线程上读写），回调里的异常原样抛给调用方。
   */
  virtual void runOnSimulation(const std::function<void()>& action) = 0;

  /**
   * 把用户输入（键盘、鼠标、游戏手柄的原始事件）
   * 经命令队列交给模拟线程，不等待执行；没有主机时丢弃。
   * 事件先交给输入钩子（手柄绑定），钩子没有截下的交给主机。
   */
  virtual void sendInput(hardware::InputEvent event) = 0;

  /** 设置输入钩子（在核心启动时设置一次）；为空时输入直接交给主机。 */
  virtual void setInputHook(std::shared_ptr<InputHook> hook) = 0;

  /** 设置机型 ROM 的来源（在核心启动时设置一次）；没有设置时通电与硬复位沿用开机时的 ROM。 */
  virtual void setMachineRomSource(MachineRomSource source) = 0;

  /**
   * 设置是否给经典 FC 接上 Family BASIC 键盘：对当前主机立即生效，
   * 之后装配的每台主机也按它设置；没有扩展口的主机（学习机）不受影响。
   * 开关改变时输入钩子收到 machineChanged，按着的键松开。
   */
  virtual void setFamilyKeyboard(bool connected) = 0;

  /**
   * 拨动机器上的彩色/单色开关：对当前主机立即生效，之后装配的每台主机也按它设置；
   * 没有这个开关的主机不受影响，只记住这个值。默认拨在彩色。
   */
  virtual void setColorSwitch(bool on) = 0;

  /**
   * 设置手动选的制式（空表示自动：卡带的插件清单声明了制式用它，
   * 其次看 NES 文件头的制式标志，都没有就是 NTSC）：
   * 之后装入的卡带都按它装配；现在装着卡带且实际制式因此改变时，用同一张卡带重新装配主机
   * （电源与运行状态保持，游戏从头开始，存档作废）；
   * 发 stateChanged（reason 为 load 或 regionChanged）。
   */
  virtual void setRegionOverride(std::optional<hardware::Region> region) = 0;

  /**
   * 主机外接设备的接通情况变了（如换了打印机型号）：重新读取手柄口的占用，
   * 变化时发 stateChanged（reason 为 inputChanged）。
   * 没有主机时什么也不做。
   */
  virtual void inputDevicesChanged() = 0;

  /**
   * 换一个端口接的设备（端口与设备的名字见 hardware/port-devices.hpp）：
   * 记入机型的端口配置（之后重新装配主机也按它），有主机时立即让主机接上新设备，
   * 手柄口的占用、鼠标的有无变化时发 stateChanged（reason 为 inputChanged）。没有主机时只记下。
   */
  virtual void setPortDevice(const std::string& port, const std::string& device) = 0;

  /**
   * 运行服务里记着的端口配置（与当前主机的接法一致：读档会把端口接回存档里的设备）；没有给过端口配置时为空。
   * 可在任意线程调用。
   */
  [[nodiscard]] virtual hardware::PortConfig portConfig() = 0;

  /**
   * 设置开机与复位后是否把最初的几帧显示为黑色：只影响交给帧输出（界面显示）
   * 的帧，机器的帧缓冲、截图与调试事件仍是真实内容；
   * 在下一次上电或复位时起作用。
   */
  virtual void setHideStartupFrames(bool hide) = 0;

  /** 设置 runtime.frame 事件的发布间隔，每 frames 帧一次；0 表示不发布（默认）。 */
  virtual void setFrameEventInterval(std::uint32_t frames) = 0;

  /**
   * 授权运行：不限速地按授权量（帧、CPU 周期、指令、扫描线）
   * 运行后暂停（运行中不输出声音）。已在授权运行中时旧的被打断（interrupted），由新的替代。
   * 运行期间收到暂停、继续、硬复位、断电、换卡带会结束它；完成或结束时发 runtime.runFinished。
   * @param quota 授权量，数量为正整数。
   * @returns 结果：运行结束后就绪；调用方可以等，也可以不等。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered；
   *   按周期、指令、扫描线授权而主机不支持调试时为 runtime.debugUnsupported。
   */
  virtual std::shared_future<RunOutcome> startRun(RunQuota quota) = 0;

  /**
   * 设置运行速度：只影响自由运行，声音按速度加快或放慢，不限速时不输出声音；不保存。
   * @return 设置之后的速度。
   */
  virtual SpeedSetting setSpeed(SpeedSetting speed) = 0;

  /** 结束正在进行的授权运行（interrupted），机器暂停；没有授权运行时没有效果。 */
  virtual void cancelRun() = 0;

  /** 手柄口的个数；没有主机时为 0。 */
  virtual unsigned padPortCount() = 0;

  /** 直接设置某个手柄口的按键（不经 mapper 脚本）；没有主机或没有这个口时丢弃。 */
  virtual void setPadButtons(unsigned port, std::uint8_t buttons) = 0;

  /**
   * 最近一次完成的画面的副本（暂停、断电后仍然有上一帧）；没有主机或还没有完成过一帧时宽高为 0。
   */
  virtual FrameImage captureFrame() = 0;

  /**
   * 单步：先暂停（打断正在进行的授权运行），再按单位运行指定的数量后保持暂停；经过的帧照常发布。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered、runtime.debugUnsupported。
   */
  virtual StepOutcome step(hardware::StepUnit unit, std::int64_t count) = 0;

  /**
   * 调试访问：在模拟线程上执行回调（运行中在下一帧边界，
   * 暂停时立即），等它执行完；回调里的异常原样抛给调用方。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered、runtime.debugUnsupported。
   */
  virtual void inspect(const std::function<void(DebugContext&)>& action) = 0;

  /**
   * 设置模拟线程上的观察者（替换已有的，传空函数取消）。主机通电时，
   * 每帧完成后、单步后、命中断点后、每次检查请求执行完后调用；
   * 回调里不要调用本服务的方法，不要抛出异常（抛出的异常只写日志）。
   */
  virtual void setObserver(std::function<void(DebugContext&)> observer) = 0;

  /**
   * 设置模拟线程上的帧钩子（替换已有的，传空函数取消）：主机通电时，每帧完成后、下一帧开始前调用，
   * 单步与检查请求之后不调用；用来在帧边界写回冻结的内存值。规则同 setObserver：
   * 回调里不要调用本服务的方法，不要抛出异常。
   */
  virtual void setFrameHook(std::function<void(DebugContext&)> hook) = 0;

  /**
   * 设置模拟线程上的主机钩子（替换已有的，传空函数取消）：装入卡带、整机开机、换用新 ROM
   * 装配好新主机之后，以及主机上电（含硬复位）之后，在执行第一条指令前调用；
   * 主机还没有通电时也会调用。用来把读补丁等交给新主机。规则同 setObserver。
   */
  virtual void setMachineHook(std::function<void(DebugContext&)> hook) = 0;

  /**
   * 开始录机器输出的声音：从下一帧起，运行、
   * 授权运行与单步之后每帧生成的采样都记（不受调速、静音和音量影响）；
   * 已在录时重新开始；记满 maxSeconds 秒后不再记。属于当前的主机，换主机后作废。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered。
   */
  virtual void startAudioCapture(std::uint32_t maxSeconds) = 0;

  /** 结束录音并取走内容；没有在录（或主机已换）时为空。 */
  virtual std::optional<AudioCapture> stopAudioCapture() = 0;

  /**
   * 开始录输入：从现在起，经 sendInput 送入的键盘、
   * 鼠标与游戏手柄事件，以及经 setPadButtons 直接设置的手柄按键，
   * 都按送入时的帧号记下来；已在录或在回放时重新开始。通电、
   * 硬复位、断电、换主机与换卡带会结束录制并丢弃已记的内容。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered。
   */
  virtual void startMovieRecording() = 0;

  /** 结束录制并取走录像；没有在录时为空。 */
  virtual std::optional<MovieData> stopMovieRecording() = 0;

  /**
   * 开始回放：以现在的帧号为 0，
   * 每当一帧完成就把该帧号上记的输入送进机器（回放的输入同样经输入钩子，
   * 所以手柄绑定与录制时一致才能得到同样的结果）；录像开头帧号为 0 的输入立即送入。
   * 回放完最后一帧后自动结束；已在录或在回放时重新开始。
   * 通电、硬复位、断电、换主机与换卡带会结束回放。
   * @throws shared::CoreError runtime.noCartridge、runtime.notPowered。
   */
  virtual void startMoviePlayback(MovieData data) = 0;

  /** 结束回放；没有在回放时没有效果。 */
  virtual void stopMoviePlayback() = 0;

  /** 录像现在的状况。 */
  virtual MovieStatus movieStatus() = 0;
};

}  /* namespace ember::contracts::runtime */
