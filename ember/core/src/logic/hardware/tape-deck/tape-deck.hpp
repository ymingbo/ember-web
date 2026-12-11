/*
 * ------------------------------------------------------------------------
 * 名称：tape-deck.hpp
 * 说明：磁带机：播放时把磁带的采样流按主时钟换成数据线上的 1 位信号与声音，录音时把主机的声音与主机送来的 1 位信号按时间记成采样。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：播放的时间都是模拟时间：位置 = 播放起点的帧号 + 经过的主时钟周期按内部帧率（来源采样率的 OVERSAMPLE 倍）换算出的帧数；
 *       内部帧由来源相邻两个采样之间线性插值得到，数据线的翻转时刻不被锁在来源的采样格上，机器程序按周期计数读数据线时读到的半周期长度不随播放时刻的相位偏移；
 *       读数据线、读位置、取声音时才把磁带处理到现在，
 *       所以没有人读时不占调度；设置了边沿通知时，向前扫描找到下一次翻转，在翻转的时刻登记一个调度器事件，事件里再回调；
 *       数据线取立体声磁带的右声道（单声道磁带的唯一声道），先经隔直滤波（真机录音机输入端有耦合电容，数字化时带进来的直流偏置不影响解调），比较器要求时再按最近几毫秒的正负峰值居中并归一（门限跟着录音的幅度与偏置走，漂移与掉幅不会让半个周期漏掉），再经施密特比较器转成 1 位信号；声音取左声道（单声道磁带的唯一声道），降采样后混进机器的声音，
 *       不论主机型号有没有接数据线；
 *       录音记的是主机的声音（每次取声音时由 mixAudio 交来）加数据线：每次翻转前，把上一个电平按经过的时间补成 32 kHz 的方波采样（±20000），
 *       数据线只在主机第一次把它拉高之后才叠加（游戏每次写手柄口都会拉低它，不能让一路直流偏置进到录音里），再按时间对齐叠加主机的声音，交给录音去向；
 *       磁带放完后自动停止，再按播放时回到开头；定位（seek）清掉缓冲与声音，从新位置重新开始处理（播放时重新锚定时间并重新扫描边沿，数据线回到静音对应的状态）；
 *       磁带机是独立的设备，不属于主机：主机通电时把自己的调度器绑定给它（bind），断电或被替换时解绑（unbind，先停止，录音在这里写完）；
 *       没绑定时磁带仍然可以载入与取出，位置保持不变，只是不能播放与录音；来源可能阻塞（外部程序解码的管道），读取发生在模拟线程；
 *       实时接入：设置了实时输入时，绑定（主机通电）时打开声音输入，把磁带机里原有的磁带收起（stash_），换上实时来源并马上播放，解绑时关闭并放回；
 *       实时来源没有总时长也不会放完，边沿扫描只向前看一小段（LIVE_SCAN_FRAMES），免得提前取走还没有到来的采样；
 *       设置了实时输出时，绑定时打开声音输出，按时间把数据线的电平补成 32 kHz 的方波送出（首次拉高数据线之前是静音），不含机器的声音；实时接入期间载入、取出、播放、停止、定位与录音都没有效果。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/tape-deck.hpp"

namespace ember::logic::hardware {

/** 磁带机。 */
class TapeDeck final : public contracts::hardware::TapeControl, public contracts::hardware::TapeLine, public contracts::hardware::TapeLiveControl, public contracts::hardware::EventListener {
 public:
  /** 录音时一个电平的采样幅度。 */
  static constexpr std::int16_t RECORD_AMPLITUDE = 20000;
  /** 一次从来源取的帧数。 */
  static constexpr std::size_t CHUNK_FRAMES = 4096;
  /** 内部帧是来源采样的几分之一：来源的相邻两个采样之间线性插值，数据线的翻转时刻才不被锁在来源的采样格上。 */
  static constexpr std::uint32_t OVERSAMPLE = EDGE_UNITS_PER_SAMPLE;
  /** 内部帧率（赫兹）。 */
  static constexpr std::uint64_t FRAME_RATE = static_cast<std::uint64_t>(contracts::hardware::TapeSource::SAMPLE_RATE) * OVERSAMPLE;
  /** 向前扫描翻转的最大距离（内部帧，1 秒）；超过时在扫描终点再登记一次扫描。 */
  static constexpr std::uint64_t SCAN_FRAMES = FRAME_RATE;
  /** 实时来源向前扫描翻转的最大距离（内部帧，5 毫秒）：实时来源里还没有到来的采样不能提前取走。 */
  static constexpr std::uint64_t LIVE_SCAN_FRAMES = FRAME_RATE / 200;
  /** 实时输出攒到这么多采样就先交给去向（采样）。 */
  static constexpr std::size_t LIVE_FLUSH_SAMPLES = 2048;

  /** 没有绑定调度器的磁带机：只能载入与取出磁带，等主机通电时绑定。 */
  TapeDeck() = default;
  /**
   * 创建后马上绑定的磁带机。
   * @param scheduler 调度器：取当前时间，登记边沿事件。
   * @param masterHz 主时钟频率（赫兹）。
   */
  TapeDeck(contracts::hardware::Scheduler& scheduler, double masterHz);
  ~TapeDeck() override;

  TapeDeck(const TapeDeck&) = delete;
  TapeDeck& operator=(const TapeDeck&) = delete;

  /**
   * 接到通电的主机上：先在原来的调度器上停止，再换成新的；磁带与位置不变。
   * @param scheduler 主机的调度器。
   * @param masterHz 主时钟频率（赫兹）。
   */
  void bind(contracts::hardware::Scheduler& scheduler, double masterHz);
  /** 断开：停止（录音在这里写完）并解除绑定；没绑定时没有效果。 */
  void unbind();
  /** 只在当前绑定的就是 scheduler 时断开：主机被替换时，旧主机不会把新主机的绑定解除。 */
  void unbind(const contracts::hardware::Scheduler& scheduler);

  // TapeControl
  [[nodiscard]] bool loaded() const override { return source_ != nullptr || recording(); }
  [[nodiscard]] bool connected() const override { return scheduler_ != nullptr; }
  [[nodiscard]] std::string name() const override { return name_; }
  [[nodiscard]] contracts::hardware::TapeMode mode() override;
  [[nodiscard]] double positionSeconds() override;
  [[nodiscard]] double durationSeconds() const override { return source_ != nullptr ? source_->durationSeconds() : 0.0; }
  [[nodiscard]] bool stereo() const override { return source_ != nullptr && source_->stereo(); }
  void load(std::unique_ptr<contracts::hardware::TapeSource> source, std::string name) override;
  void play() override;
  void seek(double seconds) override;
  void record(std::unique_ptr<contracts::hardware::TapeSink> sink, std::string name, double startSeconds = 0.0) override;
  void stop() override;
  void eject() override;
  [[nodiscard]] bool liveSource() const override { return live_; }
  [[nodiscard]] contracts::hardware::MediaRestorer* restorer() const override { return restorer_; }
  void setRestorer(contracts::hardware::MediaRestorer* restorer) override { restorer_ = restorer; }

  // TapeLine
  [[nodiscard]] bool level() override;
  void drive(bool high) override;
  void setComparator(const contracts::hardware::TapeComparator& comparator) override;
  void setEdgeListener(std::function<void(bool level, std::uint32_t unitsSincePrevious)> listener) override;

  // EventListener
  void onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) override;

  // TapeLiveControl
  void setLiveInput(InputOpener opener, std::string name) override;
  void setLiveOutput(OutputOpener opener) override;
  void stopVirtual() override;
  bool startLiveRecording(std::unique_ptr<contracts::hardware::TapeCaptureSink> sink) override;
  void stopLiveRecording() override;
  [[nodiscard]] bool liveRecording() const override { return liveCapture_ != nullptr; }
  [[nodiscard]] double liveRecordedSeconds() const override { return static_cast<double>(liveRecordedFrames_) / contracts::hardware::TapeSource::SAMPLE_RATE; }
  [[nodiscard]] bool liveInputConfigured() const override { return static_cast<bool>(liveInputOpener_); }
  [[nodiscard]] bool liveInputActive() const override { return live_; }
  [[nodiscard]] bool liveOutputConfigured() const override { return static_cast<bool>(liveOutputOpener_); }
  [[nodiscard]] bool liveOutputActive() const override { return liveOutput_ != nullptr; }

  /** 设置声音的输出采样率（赫兹）；0 表示不产生声音。 */
  void setAudioRate(unsigned rate);

  /**
   * 机器的声音经过磁带机：播放时把磁带的声音加进 samples；多出的留到下次。录音时把 samples（机器完整的声音）记进磁带。
   * 机器每次取走声音时调用，samples 的采样率是 setAudioRate 设置的采样率。
   */
  void mixAudio(std::vector<float>& samples);

 private:
  using Frame = std::array<std::int16_t, 2>;

  /** 事件标记：数据线翻转、继续扫描、磁带放完。 */
  enum Tag : std::uint32_t { TagEdge = 0, TagRescan = 1, TagEnd = 2 };

  [[nodiscard]] bool recording() const { return mode_ == contracts::hardware::TapeMode::Recording; }

  /** 当前时间；没有绑定调度器时为 0（此时不会在播放或录音，用不到它）。 */
  [[nodiscard]] contracts::hardware::MasterTime now() const { return scheduler_ == nullptr ? 0 : scheduler_->now(); }

  /** 播放中当前时刻对应的帧号（正在放的那一帧）。 */
  [[nodiscard]] std::uint64_t frameAt(contracts::hardware::MasterTime now) const;
  /** 某一帧对应的主时钟时间（向上取整，保证到点时 frameAt 不小于它）。 */
  [[nodiscard]] contracts::hardware::MasterTime tickOf(std::uint64_t frame) const;
  /** 把播放处理到现在。 */
  void advanceTo(contracts::hardware::MasterTime now);
  /** 保证缓冲里有这一帧；来源已经放完时返回 false。 */
  bool ensureBuffered(std::uint64_t frame);
  /** 处理一帧：比较器与声音。 */
  void processFrame(const Frame& frame);
  /** 施密特比较器：给出新的内部状态。 */
  [[nodiscard]] bool schmitt(bool state, std::int16_t sample) const;
  /** 磁带放完：停止，位置停在结尾。 */
  void finishPlayback();
  /** 清掉缓冲，回到开头（来源倒带）。 */
  void rewindSource();
  /** 交流耦合：滤波状态与插值用的上一个来源采样清零（定位、倒带、换带时调用）。 */
  void resetDcBlock() {
    dcPreviousIn_ = 0;
    dcPreviousOut_ = 0;
    peakPositive_ = 0;
    peakNegative_ = 0;
    hasPreviousSource_ = false;
  }
  /** 交流耦合：数据声道的一个采样经过隔直滤波，滤掉直流偏置；比较器要求自适应时再按峰值居中并归一。 */
  [[nodiscard]] std::int16_t blockDc(std::int16_t sample);
  /** 重新向前扫描下一次翻转并登记事件。 */
  void scheduleNextEdge();
  void cancelEvent();
  /** 录音：把上一个电平补到现在。 */
  void renderRecording(contracts::hardware::MasterTime now);
  /** 录音：把 samples 叠加到还没有混入声音的数据线采样上。 */
  void mixRecordedAudio(const std::vector<float>& samples);
  /** 把已经混好的采样交给去向；all 为真时连没有混入声音的也一起交出。 */
  void flushRecording(bool all);

  /** 开始播放：从 processed_ 处锚定时间并扫描边沿。 */
  void startPlayback();
  /** 停止播放：先把播放处理到现在。 */
  void stopPlayback();
  /** 边沿扫描一次向前看的最大距离（帧）。 */
  [[nodiscard]] std::uint64_t scanLimit() const { return live_ ? LIVE_SCAN_FRAMES : SCAN_FRAMES; }
  /** 清空播放状态：缓冲、位置、滤波与声音（来源与名字不动）。 */
  void resetPlayback();
  /** 实时输入：主机通电时打开来源，把原有的磁带收起并开始播放；没有设置或打不开时什么都不做。 */
  void beginLiveInput();
  /** 实时输入：关闭来源，放回收起的磁带。 */
  void endLiveInput();
  /** 把实时录音的去向写完并关闭（写不完时抛出异常，状态已经回到没在录）。 */
  void finishLiveRecording();
  /** 实时输出：主机通电时打开去向。 */
  void beginLiveOutput();
  /** 实时输出：把没有交出的采样交出并关闭去向。 */
  void endLiveOutput();
  /** 实时输出：把数据线的电平按时间补成采样。 */
  void renderLive(contracts::hardware::MasterTime now);
  /** 实时输出：把已经补好的采样交给去向。 */
  void flushLive();

  /** 主机的调度器；没有接在通电的主机上时为空。 */
  contracts::hardware::Scheduler* scheduler_{nullptr};
  /** 每帧（96 kHz）占的主时钟周期数。 */
  double ticksPerFrame_{1};
  double masterHz_{1};

  std::unique_ptr<contracts::hardware::TapeSource> source_;
  std::unique_ptr<contracts::hardware::TapeSink> sink_;
  std::string name_;
  contracts::hardware::MediaRestorer* restorer_{nullptr};
  contracts::hardware::TapeMode mode_{contracts::hardware::TapeMode::Stopped};

  // 播放
  double anchorTick_{0};
  std::uint64_t anchorFrame_{0};
  /** 下一个要处理的帧号。 */
  std::uint64_t processed_{0};
  std::deque<Frame> buffer_;
  /** buffer_ 第一帧的帧号。 */
  std::uint64_t bufferBase_{0};
  bool endOfSource_{false};
  /** 来源放完时的总帧数。 */
  std::uint64_t endFrame_{0};
  contracts::hardware::TapeComparator comparator_;
  bool schmittState_{false};
  /** 隔直滤波的上一个输入与输出。 */
  double dcPreviousIn_{0};
  double dcPreviousOut_{0};
  /** 自适应门限跟踪的正、负峰值。 */
  double peakPositive_{0};
  double peakNegative_{0};
  /** 插值用的上一个来源采样（已隔直）；还没有时为假。 */
  Frame previousSource_{};
  bool hasPreviousSource_{false};

  // 声音
  unsigned audioRate_{0};
  double framesPerAudioSample_{0};
  double audioPhase_{0};
  double audioSum_{0};
  double audioCount_{0};
  std::vector<float> audioPending_;

  // 边沿
  std::function<void(bool, std::uint32_t)> listener_;
  contracts::hardware::EventId eventId_{contracts::hardware::NO_EVENT};
  std::uint64_t scanFrame_{0};
  bool scanState_{false};
  std::uint64_t pendingEdgeFrame_{0};
  bool pendingEdgeLevel_{false};
  std::uint64_t lastEdgeFrame_{0};

  // 录音
  bool driven_{false};
  double recordStartTick_{0};
  /** 录音开始处在磁带上的位置（秒）。 */
  double recordStartSeconds_{0};
  std::uint64_t recordedSamples_{0};
  bool recordLevel_{false};
  /** 录音以来主机是否拉高过数据线：没有拉高过时数据线不叠加。 */
  bool recordLineUsed_{false};
  /** 已按数据线渲染、等待交给去向的采样；前 recordMixed_ 个已经叠加了机器的声音。 */
  std::vector<std::int16_t> recordBuffer_;
  std::size_t recordMixed_{0};

  // 实时接入
  /** 实时输入是否已经打开（来源是实时来源，原有的磁带收在 stash_ 里）。 */
  bool live_{false};
  InputOpener liveInputOpener_;
  std::string liveInputName_;
  OutputOpener liveOutputOpener_;
  std::unique_ptr<contracts::hardware::TapeSink> liveOutput_;
  /** 实时输入的录音去向与已录的帧数：磁带机从实时来源读到的每一帧都会同时写进去。 */
  std::unique_ptr<contracts::hardware::TapeCaptureSink> liveCapture_;
  std::uint64_t liveRecordedFrames_{0};
  double liveStartTick_{0};
  std::uint64_t liveRendered_{0};
  bool liveLevel_{false};
  /** 实时输出以来主机是否拉高过数据线：没有拉高过时输出静音。 */
  bool liveLineUsed_{false};
  std::vector<std::int16_t> liveBuffer_;
  /** 实时输入打开期间收起的虚拟磁带：来源、名字与播放位置。 */
  struct Stash {
    bool valid{false};
    std::unique_ptr<contracts::hardware::TapeSource> source;
    std::string name;
    std::deque<Frame> buffer;
    std::uint64_t bufferBase{0};
    std::uint64_t processed{0};
    bool endOfSource{false};
    std::uint64_t endFrame{0};
  };
  Stash stash_;
};

}  // namespace ember::logic::hardware
