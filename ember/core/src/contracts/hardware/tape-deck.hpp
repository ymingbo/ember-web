/*
 * ------------------------------------------------------------------------
 * 名称：tape-deck.hpp
 * 说明：硬件契约：磁带机。磁带的声音来源与录音去向、磁带机的控制接口（给介质模块用）、磁带机与主机之间的信号线。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：磁带是一个声音文件：单声道时整路是数据线（Family BASIC 的 SAVE 与 LOAD），立体声时右声道是数据线（声像磁带，卡带上的电路取数据）；
 *       播放时磁带的声音（立体声取左声道，单声道取唯一的声道）经主机的声音输出播放，与主机型号和卡带有没有取数据线无关；
 *       录音记的是主机的声音输出，再加上主机经数据线送来的 1 位信号；
 *       两种磁带走的是同一个磁带机与同一组信号线；
 *       解码在契约之外：来源对磁带机只表现为 96 kHz、16 位、左右交错的采样流，由读取它的基础设施负责把任意声音文件转成这种流；
 *       信号线的时间都是主时钟换算出来的模拟时间，与真实时间无关：暂停、断电时磁带不走；
 *       磁带机是独立的外置设备，不属于主机：磁带随时可以载入与取出（没有主机、没有通电也行），换卡带、断电都不会丢；
 *       只要有主机通电并接上它（connected），不论主机型号与卡带，都能播放与录音（暂停也算通电）；主机断电或被替换时磁带机自动停止；
 *       实时接入（TapeLiveControl）：磁带接口连到电脑的声音输入与声音输出，输入始终播放、输出始终送出数据线的信号，只在接在通电的主机上时才打开设备，主机断电时关闭。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ember::contracts::hardware {

class MediaRestorer;

/** 磁带的声音来源：96 kHz、16 位、左右交错的采样流。 */
class TapeSource {
 public:
  /** 来源给出的采样率（赫兹）。 */
  static constexpr unsigned SAMPLE_RATE = 96000;

  virtual ~TapeSource() = default;

  /**
   * 取下一批采样，可能阻塞到有数据为止。
   * @param interleaved 输出缓冲，左右声道交错，至少 frames * 2 个值。
   * @param frames 请求的帧数。
   * @return 实际给出的帧数；0 表示磁带放完。
   */
  virtual std::size_t read(std::int16_t* interleaved, std::size_t frames) = 0;

  /** 倒带：下次 read 从头给出。 */
  virtual void rewind() = 0;

  /**
   * 定位：下次 read 从第 frame 帧给出；超过结尾时下次 read 返回 0。
   * 默认倒带后读掉前面的帧；能直接跳转的来源重写它。
   */
  virtual void seek(std::uint64_t frame) {
    rewind();
    std::vector<std::int16_t> scratch(SEEK_SCRATCH_FRAMES * 2);
    while (frame > 0) {
      const std::size_t count = read(scratch.data(), static_cast<std::size_t>(std::min<std::uint64_t>(frame, SEEK_SCRATCH_FRAMES)));
      if (count == 0) return;
      frame -= count;
    }
  }

  /** 总时长（秒）；不知道时为 0。 */
  [[nodiscard]] virtual double durationSeconds() const = 0;

  /** 是否是立体声磁带：是则左声道是声音、右声道是数据；否则整路是数据，两个声道相同，不出声。 */
  [[nodiscard]] virtual bool stereo() const = 0;

 private:
  /** 默认定位一次读掉的帧数。 */
  static constexpr std::size_t SEEK_SCRATCH_FRAMES = 8192;
};

/** 录音的去向：单声道、16 位的采样流。 */
class TapeSink {
 public:
  /** 录音的采样率（赫兹）。 */
  static constexpr unsigned SAMPLE_RATE = 32000;

  virtual ~TapeSink() = default;

  /** 追加一批采样。 */
  virtual void write(const std::int16_t* samples, std::size_t count) = 0;

  /** 录完：补全文件并关闭。 */
  virtual void finish() = 0;
};

/** 实时输入录音的去向：96 kHz、16 位、左右交错的采样流，与磁带的声音来源同一种格式。 */
class TapeCaptureSink {
 public:
  virtual ~TapeCaptureSink() = default;

  /** 追加一批采样（左右交错，共 frames 帧）。 */
  virtual void write(const std::int16_t* interleaved, std::size_t frames) = 0;

  /** 录完：补全文件并关闭。 */
  virtual void finish() = 0;
};

/** 磁带机的工作状态。 */
enum class TapeMode : std::uint8_t {
  /** 停止。 */
  Stopped,
  /** 播放。 */
  Playing,
  /** 录音。 */
  Recording
};

/** 磁带机的控制接口：介质模块经它载入、取出、播放、录音与停止。 */
class TapeControl {
 public:
  virtual ~TapeControl() = default;

  /** 里面是否有磁带。 */
  [[nodiscard]] virtual bool loaded() const = 0;

  /** 是否接在通电的主机上：只有接上时才能播放与录音（与主机型号无关）；没接上时只能载入与取出磁带。 */
  [[nodiscard]] virtual bool connected() const = 0;

  /** 磁带的名字（文件名），没有磁带时为空。 */
  [[nodiscard]] virtual std::string name() const = 0;

  /** 工作状态。 */
  [[nodiscard]] virtual TapeMode mode() = 0;

  /** 当前位置（秒）；录音时是已录的时长。 */
  [[nodiscard]] virtual double positionSeconds() = 0;

  /** 总时长（秒）；不知道或没有磁带时为 0。 */
  [[nodiscard]] virtual double durationSeconds() const = 0;

  /** 当前的磁带是否是立体声（左声道是声音）。 */
  [[nodiscard]] virtual bool stereo() const = 0;

  /**
   * 放入一盘可以播放的磁带，位置回到开头；原来的磁带被取出。
   * @param source 声音来源。
   * @param name 显示用的名字。
   */
  virtual void load(std::unique_ptr<TapeSource> source, std::string name) = 0;

  /** 开始播放；没有磁带、没有接上主机或已在播放、录音时没有效果。 */
  virtual void play() = 0;

  /**
   * 定位到磁带的某个位置；停止与播放时都可以（播放时从新位置继续），不要求接上主机；没有磁带或在录音时没有效果。
   * @param seconds 位置（秒），小于 0 按 0，超过总时长按总时长。
   */
  virtual void seek(double seconds) = 0;

  /**
   * 放入一盘录音用的磁带并开始录音，原来的磁带被取出；没有接上主机时没有效果。
   * @param sink 录音的去向。
   * @param name 显示用的名字。
   * @param startSeconds 录音开始处在磁带上的位置（秒）：录音时的位置从它开始计；去向自己负责保留这个位置前后的原有内容。
   */
  virtual void record(std::unique_ptr<TapeSink> sink, std::string name, double startSeconds = 0.0) = 0;

  /** 停止播放或录音；录音停止时把录到的内容写完。已经停止时没有效果。 */
  virtual void stop() = 0;

  /** 取出磁带（先停止）。 */
  virtual void eject() = 0;

  /** 磁带机里现在是不是实时输入的来源（不是文件，存档不记它）。 */
  [[nodiscard]] virtual bool liveSource() const { return false; }

  /** 读档时用的介质还原；没有挂上时为空。 */
  [[nodiscard]] virtual MediaRestorer* restorer() const { return nullptr; }

  /** 挂上介质还原（组装阶段，由介质服务设置）；传空取消。 */
  virtual void setRestorer(MediaRestorer* restorer) { static_cast<void>(restorer); }
};

/**
 * 数据线的比较器：把 16 位采样转成 1 位信号。采样不低于 high 时为 1，不高于 low 时为 0，之间保持原值（施密特触发）；invert 为真时输出取反。
 * adaptiveMs 不为 0 时，采样在比较之前先按最近 adaptiveMs 毫秒内的正负峰值居中并归一（中点为 0，幅度折成 16000，幅度不到 1000 按 1000 算），
 * 门限不再依赖录音的幅度与偏置，录音里的缓慢漂移与掉幅不会让半个周期漏掉。
 */
struct TapeComparator {
  std::int16_t low{-3072};
  std::int16_t high{3072};
  bool invert{false};
  std::uint16_t adaptiveMs{0};
};

/** 磁带机与主机之间的信号线。 */
class TapeLine {
 public:
  virtual ~TapeLine() = default;

  /** 磁带送给主机的 1 位信号（没有播放时保持最后的值）。 */
  [[nodiscard]] virtual bool level() = 0;

  /** 主机送给磁带机的 1 位信号；录音时记录下来。 */
  virtual void drive(bool high) = 0;

  /** 设置比较器；默认是 ±3072 的施密特触发、不取反。 */
  virtual void setComparator(const TapeComparator& comparator) = 0;

  /**
   * 设置边沿通知：播放时数据线每次翻转，在翻转的时刻回调；参数是翻转后的电平与距上一次翻转的时间，
   * 单位是 1/EDGE_UNITS_PER_SAMPLE 个采样（96 kHz 的 1/8，翻转时刻按相邻采样之间的插值定，不在采样格上）。
   * 传空函数取消。
   */
  virtual void setEdgeListener(std::function<void(bool level, std::uint32_t unitsSincePrevious)> listener) = 0;

  /** 边沿通知里一个采样分成的份数。 */
  static constexpr std::uint32_t EDGE_UNITS_PER_SAMPLE = 8;
};

/**
 * 磁带机的实时接入：磁带接口直接连到电脑的声音输入与声音输出，相当于把真录音机的放音端与录音端接在机器上。
 * 接入的是“打开设备的办法”（工厂函数）：磁带机接在通电的主机上时才调用它打开设备，主机断电时关闭设备；
 * 设置与查询都在模拟线程上进行，工厂函数也在模拟线程上调用。
 */
class TapeLiveControl {
 public:
  /** 打开声音输入：成功返回来源，打不开返回空指针。来源不能阻塞，没有数据时给出静音，也不能返回 0（返回 0 表示磁带放完）。 */
  using InputOpener = std::function<std::unique_ptr<TapeSource>()>;
  /** 打开声音输出：成功返回去向，打不开返回空指针。 */
  using OutputOpener = std::function<std::unique_ptr<TapeSink>()>;

  virtual ~TapeLiveControl() = default;

  /**
   * 设置实时输入：接在通电的主机上时马上打开并开始播放，没有通电时等主机通电再打开；
   * 打开期间磁带机里原有的磁带被收起（位置与内容不变），关闭后放回；录音在收起前先停止。
   * @param opener 打开声音输入的办法；空函数表示取消，已经打开的随即关闭。
   * @param name 磁带机里显示的名字（声音输入设备的名称）。
   */
  virtual void setLiveInput(InputOpener opener, std::string name) = 0;

  /**
   * 设置实时输出：接在通电的主机上时马上打开，没有通电时等主机通电再打开；
   * 打开期间把数据线的信号按时间补成方波送出（只有数据线，不含机器的声音）。
   * @param opener 打开声音输出的办法；空函数表示取消，已经打开的随即关闭。
   */
  virtual void setLiveOutput(OutputOpener opener) = 0;

  /**
   * 停止虚拟磁带机的播放与录音：切到物理接入前调用，录音先写完（写不完也照常停止，调用方无法处理），磁带留在里面；
   * 已经打开实时输入时磁带机里没有虚拟的播放与录音，没有效果。
   */
  virtual void stopVirtual() = 0;

  /**
   * 开始把实时输入原样录成文件：此后磁带机读到的每一帧实时输入同时写进去向，直到 stopLiveRecording、实时输入关闭（主机断电、取消接入）。
   * 实时输入没有打开或已经在录时没有效果。
   * @param sink 录音的去向。
   * @return 是否开始了录音。
   */
  virtual bool startLiveRecording(std::unique_ptr<TapeCaptureSink> sink) = 0;

  /** 停止实时录音并把去向写完；没有在录时没有效果。 */
  virtual void stopLiveRecording() = 0;

  /** 是否正在把实时输入录成文件。 */
  [[nodiscard]] virtual bool liveRecording() const = 0;

  /** 这次实时录音已经录下的时长（秒）；没有在录时为 0。 */
  [[nodiscard]] virtual double liveRecordedSeconds() const = 0;

  /** 是否设置了实时输入（不论有没有打开）。 */
  [[nodiscard]] virtual bool liveInputConfigured() const = 0;
  /** 实时输入此刻是否已经打开并在播放。 */
  [[nodiscard]] virtual bool liveInputActive() const = 0;
  /** 是否设置了实时输出（不论有没有打开）。 */
  [[nodiscard]] virtual bool liveOutputConfigured() const = 0;
  /** 实时输出此刻是否已经打开。 */
  [[nodiscard]] virtual bool liveOutputActive() const = 0;
};

}  // namespace ember::contracts::hardware
