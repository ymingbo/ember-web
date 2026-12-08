/*
 * ------------------------------------------------------------------------
 * 名称：tape-deck.cpp
 * 说明：磁带机的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/tape-deck/tape-deck.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::hardware {

namespace {

namespace hw = contracts::hardware;

/** 帧号换算的容差，使事件时间与帧号互相换算时不因浮点误差差 1 帧。 */
constexpr double FRAME_EPSILON = 1e-6;
/** 事件时间取整时留的余量（占一帧的比例），比 FRAME_EPSILON 小。 */
constexpr double TICK_EPSILON = 1e-9;
/** 声音电平的比例：满幅 16 位采样换成这个幅度。 */
constexpr double AUDIO_SCALE = 0.8;
/** 录音里机器声音的比例：满幅浮点采样换成 16 位。 */
constexpr double RECORD_AUDIO_SCALE = 32767.0;
/** 录音缓冲攒到这么多采样就交给去向。 */
constexpr std::size_t RECORD_FLUSH_SAMPLES = 16384;
/** 隔直滤波的截止频率（赫兹）：远低于 770 Hz 的引导音，只滤掉直流偏置。 */
constexpr double DC_BLOCK_CUTOFF_HZ = 2.0;
constexpr double PI = 3.14159265358979323846;
/** 自适应门限：归一后的半幅值；门限（比较器的 low、high）按这个幅度写。 */
constexpr double ADAPTIVE_NORMAL_AMPLITUDE = 16000.0;
/** 自适应门限：幅度的下限（比这更弱的当作噪声，不放大到满幅）。 */
constexpr double ADAPTIVE_MIN_AMPLITUDE = 1000.0;

}  // namespace

TapeDeck::TapeDeck(hw::Scheduler& scheduler, double masterHz) { bind(scheduler, masterHz); }

TapeDeck::~TapeDeck() {
  cancelEvent();
  try {
    if (recording()) stop();
  } catch (...) {
    // 析构时无法再报告，录音文件保留已写入的部分。
  }
}

void TapeDeck::bind(hw::Scheduler& scheduler, double masterHz) {
  if (masterHz <= 0) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "磁带机的主时钟频率必须大于 0");
  unbind();
  scheduler_ = &scheduler;
  masterHz_ = masterHz;
  ticksPerFrame_ = masterHz / static_cast<double>(FRAME_RATE);
  beginLiveInput();
  beginLiveOutput();
}

void TapeDeck::unbind() {
  // 实时接入先关闭（原有的磁带放回），再在原来的调度器上停止；录音写完时出错也要解除绑定，异常照常抛出。
  endLiveOutput();
  endLiveInput();
  try {
    stop();
  } catch (...) {
    cancelEvent();
    scheduler_ = nullptr;
    throw;
  }
  cancelEvent();
  scheduler_ = nullptr;
}

void TapeDeck::unbind(const hw::Scheduler& scheduler) {
  if (scheduler_ == &scheduler) unbind();
}

// ---------------------------------------------------------------- 时间换算

std::uint64_t TapeDeck::frameAt(hw::MasterTime now) const {
  const double elapsed = static_cast<double>(now) - anchorTick_;
  if (elapsed <= 0) return anchorFrame_;
  return anchorFrame_ + static_cast<std::uint64_t>(std::floor(elapsed / ticksPerFrame_ + FRAME_EPSILON));
}

hw::MasterTime TapeDeck::tickOf(std::uint64_t frame) const {
  const double ticks = anchorTick_ + static_cast<double>(frame - anchorFrame_) * ticksPerFrame_ - TICK_EPSILON * ticksPerFrame_;
  return static_cast<hw::MasterTime>(std::ceil(ticks));
}

// ---------------------------------------------------------------- 播放处理

bool TapeDeck::schmitt(bool state, std::int16_t sample) const {
  if (sample >= comparator_.high) return true;
  if (sample <= comparator_.low) return false;
  return state;
}

std::int16_t TapeDeck::blockDc(std::int16_t sample) {
  constexpr double pole = 1.0 - 2.0 * PI * DC_BLOCK_CUTOFF_HZ / hw::TapeSource::SAMPLE_RATE;
  const double input = sample;
  const double output = input - dcPreviousIn_ + pole * dcPreviousOut_;
  dcPreviousIn_ = input;
  dcPreviousOut_ = output;
  double filtered = output;
  if (comparator_.adaptiveMs != 0) {
    // 正、负峰值立刻跟上新的峰，缓慢地向当前采样回落；用两个峰的中点与半幅把采样居中并归一
    const double release = 1.0 / (comparator_.adaptiveMs * 0.001 * hw::TapeSource::SAMPLE_RATE);
    if (output > peakPositive_) peakPositive_ = output;
    else peakPositive_ -= (peakPositive_ - output) * release;
    if (output < peakNegative_) peakNegative_ = output;
    else peakNegative_ += (output - peakNegative_) * release;
    const double middle = (peakPositive_ + peakNegative_) / 2.0;
    const double amplitude = std::max((peakPositive_ - peakNegative_) / 2.0, ADAPTIVE_MIN_AMPLITUDE);
    filtered = (output - middle) * ADAPTIVE_NORMAL_AMPLITUDE / amplitude;
  }
  return static_cast<std::int16_t>(std::clamp(filtered, -32768.0, 32767.0));
}

bool TapeDeck::ensureBuffered(std::uint64_t frame) {
  while (frame >= bufferBase_ + buffer_.size()) {
    if (endOfSource_ || source_ == nullptr) return false;
    std::vector<std::int16_t> chunk(CHUNK_FRAMES * 2);
    const std::size_t count = source_->read(chunk.data(), CHUNK_FRAMES);
    if (count == 0) {
      // 最后一个采样之后补满它所占的内部帧，磁带的总帧数才是来源帧数的整数倍
      if (hasPreviousSource_) buffer_.insert(buffer_.end(), OVERSAMPLE - 1, previousSource_);
      endOfSource_ = true;
      endFrame_ = bufferBase_ + buffer_.size();
      continue;
    }
    if (live_ && liveCapture_ != nullptr) {
      liveCapture_->write(chunk.data(), count);
      liveRecordedFrames_ += count;
    }
    for (std::size_t index = 0; index < count; ++index) {
      const Frame current{chunk[index * 2], blockDc(chunk[index * 2 + 1])};
      // 来源的第 m 个采样落在内部帧 m * OVERSAMPLE 上；开头与定位后的第一个采样前面没有可插值的，只放它自己
      const std::int32_t steps = hasPreviousSource_ ? static_cast<std::int32_t>(OVERSAMPLE) : 1;
      const Frame previous = hasPreviousSource_ ? previousSource_ : current;
      for (std::int32_t step = 1; step <= steps; ++step) {
        Frame inner{};
        for (std::size_t channel = 0; channel < 2; ++channel) {
          const std::int32_t from = previous[channel];
          const std::int32_t to = current[channel];
          inner[channel] = static_cast<std::int16_t>(from + (to - from) * step / steps);
        }
        buffer_.push_back(inner);
      }
      previousSource_ = current;
      hasPreviousSource_ = true;
    }
  }
  return true;
}

void TapeDeck::processFrame(const Frame& frame) {
  schmittState_ = schmitt(schmittState_, frame[1]);
  if (audioRate_ == 0) return;
  audioSum_ += frame[0];
  audioCount_ += 1.0;
  audioPhase_ += 1.0;
  if (audioPhase_ >= framesPerAudioSample_) {
    audioPending_.push_back(static_cast<float>(audioSum_ / audioCount_ / 32768.0 * AUDIO_SCALE));
    audioPhase_ -= framesPerAudioSample_;
    audioSum_ = 0;
    audioCount_ = 0;
    if (audioPending_.size() > audioRate_) audioPending_.erase(audioPending_.begin(), audioPending_.begin() + static_cast<std::ptrdiff_t>(audioRate_ / 2));
  }
}

void TapeDeck::advanceTo(hw::MasterTime now) {
  if (mode_ != hw::TapeMode::Playing) return;
  const std::uint64_t target = frameAt(now);
  while (processed_ <= target) {
    if (!ensureBuffered(processed_)) {
      finishPlayback();
      return;
    }
    processFrame(buffer_[static_cast<std::size_t>(processed_ - bufferBase_)]);
    ++processed_;
  }
  while (bufferBase_ < processed_ && !buffer_.empty()) {
    buffer_.pop_front();
    ++bufferBase_;
  }
}

void TapeDeck::finishPlayback() {
  mode_ = hw::TapeMode::Stopped;
  processed_ = endFrame_;
  cancelEvent();
}

void TapeDeck::rewindSource() {
  if (source_ != nullptr) source_->rewind();
  buffer_.clear();
  bufferBase_ = 0;
  processed_ = 0;
  endOfSource_ = false;
  endFrame_ = 0;
  resetDcBlock();
  schmittState_ = schmitt(false, 0);
}

// ---------------------------------------------------------------- 边沿事件

void TapeDeck::cancelEvent() {
  if (eventId_ != hw::NO_EVENT && scheduler_ != nullptr) scheduler_->cancel(eventId_);
  eventId_ = hw::NO_EVENT;
}

void TapeDeck::scheduleNextEdge() {
  cancelEvent();
  if (!listener_ || mode_ != hw::TapeMode::Playing) return;
  if (scanFrame_ < processed_) {
    scanFrame_ = processed_;
    scanState_ = schmittState_;
  }
  const std::uint64_t limit = scanFrame_ + scanLimit();
  const bool previousLevel = scanState_ != comparator_.invert;
  while (scanFrame_ < limit) {
    if (!ensureBuffered(scanFrame_)) {
      eventId_ = scheduler_->scheduleAt(tickOf(endFrame_), *this, TagEnd);
      return;
    }
    const bool state = schmitt(scanState_, buffer_[static_cast<std::size_t>(scanFrame_ - bufferBase_)][1]);
    const bool levelNow = state != comparator_.invert;
    scanState_ = state;
    if (levelNow != previousLevel) {
      pendingEdgeFrame_ = scanFrame_;
      pendingEdgeLevel_ = levelNow;
      ++scanFrame_;
      eventId_ = scheduler_->scheduleAt(tickOf(pendingEdgeFrame_), *this, TagEdge);
      return;
    }
    ++scanFrame_;
  }
  eventId_ = scheduler_->scheduleAt(tickOf(scanFrame_), *this, TagRescan);
}

void TapeDeck::onEvent(hw::MasterTime when, std::uint32_t tag) {
  eventId_ = hw::NO_EVENT;
  if (mode_ != hw::TapeMode::Playing) return;
  advanceTo(when);
  if (mode_ != hw::TapeMode::Playing) return;
  if (tag == TagEdge) {
    const std::uint64_t delta = pendingEdgeFrame_ - lastEdgeFrame_;
    lastEdgeFrame_ = pendingEdgeFrame_;
    if (listener_) listener_(pendingEdgeLevel_, static_cast<std::uint32_t>(delta));
  }
  scheduleNextEdge();
}

// ---------------------------------------------------------------- TapeControl

hw::TapeMode TapeDeck::mode() {
  advanceTo(now());
  return mode_;
}

double TapeDeck::positionSeconds() {
  const hw::MasterTime current = now();
  if (mode_ == hw::TapeMode::Recording) return std::max(0.0, recordStartSeconds_ + (static_cast<double>(current) - recordStartTick_) / masterHz_);
  advanceTo(current);
  const std::uint64_t frame = mode_ == hw::TapeMode::Playing ? frameAt(current) : processed_;
  return static_cast<double>(frame) / static_cast<double>(FRAME_RATE);
}

void TapeDeck::load(std::unique_ptr<hw::TapeSource> source, std::string name) {
  if (live_) return;
  eject();
  source_ = std::move(source);
  name_ = std::move(name);
}

void TapeDeck::startPlayback() {
  mode_ = hw::TapeMode::Playing;
  anchorTick_ = static_cast<double>(now());
  anchorFrame_ = processed_;
  scanFrame_ = processed_;
  scanState_ = schmittState_;
  lastEdgeFrame_ = processed_;
  scheduleNextEdge();
}

void TapeDeck::stopPlayback() {
  if (mode_ != hw::TapeMode::Playing) return;
  advanceTo(now());
  mode_ = hw::TapeMode::Stopped;
  cancelEvent();
}

void TapeDeck::play() {
  if (live_ || scheduler_ == nullptr || source_ == nullptr || mode_ != hw::TapeMode::Stopped) return;
  if (endOfSource_ && processed_ >= endFrame_) rewindSource();
  startPlayback();
}

void TapeDeck::seek(double seconds) {
  if (live_ || source_ == nullptr || mode_ == hw::TapeMode::Recording) return;
  // 先把播放处理到现在：此时磁带可能刚好放完而停止
  advanceTo(now());
  const double total = source_->durationSeconds();
  double clamped = std::max(0.0, seconds);
  if (total > 0) clamped = std::min(clamped, total);
  const auto sourceFrame = static_cast<std::uint64_t>(std::llround(clamped * hw::TapeSource::SAMPLE_RATE));
  const std::uint64_t frame = sourceFrame * OVERSAMPLE;
  const bool playing = mode_ == hw::TapeMode::Playing;
  if (playing) cancelEvent();
  source_->seek(sourceFrame);
  buffer_.clear();
  bufferBase_ = frame;
  processed_ = frame;
  endOfSource_ = false;
  endFrame_ = 0;
  resetDcBlock();
  schmittState_ = schmitt(false, 0);
  audioPending_.clear();
  audioPhase_ = 0;
  audioSum_ = 0;
  audioCount_ = 0;
  if (!playing) return;
  anchorTick_ = static_cast<double>(now());
  anchorFrame_ = frame;
  scanFrame_ = frame;
  scanState_ = schmittState_;
  lastEdgeFrame_ = frame;
  scheduleNextEdge();
}

void TapeDeck::record(std::unique_ptr<hw::TapeSink> sink, std::string name, double startSeconds) {
  if (live_ || scheduler_ == nullptr) return;
  eject();
  sink_ = std::move(sink);
  name_ = std::move(name);
  mode_ = hw::TapeMode::Recording;
  recordStartTick_ = static_cast<double>(now());
  recordStartSeconds_ = std::max(0.0, startSeconds);
  recordedSamples_ = 0;
  recordLevel_ = driven_;
  recordLineUsed_ = driven_;
  recordBuffer_.clear();
  recordMixed_ = 0;
}

void TapeDeck::stop() {
  if (live_) return;
  if (mode_ == hw::TapeMode::Playing) {
    stopPlayback();
  } else if (mode_ == hw::TapeMode::Recording) {
    renderRecording(now());
    flushRecording(true);
    // 先让磁带机回到空闲，再写完文件：写完时出错抛出异常，状态也是一致的。
    const std::unique_ptr<hw::TapeSink> sink = std::move(sink_);
    name_.clear();
    mode_ = hw::TapeMode::Stopped;
    if (sink != nullptr) sink->finish();
  }
}

void TapeDeck::eject() {
  if (live_) return;
  stop();
  source_.reset();
  sink_.reset();
  name_.clear();
  resetPlayback();
}

void TapeDeck::resetPlayback() {
  buffer_.clear();
  bufferBase_ = 0;
  processed_ = 0;
  endOfSource_ = false;
  endFrame_ = 0;
  resetDcBlock();
  schmittState_ = schmitt(false, 0);
  audioPending_.clear();
  audioPhase_ = 0;
  audioSum_ = 0;
  audioCount_ = 0;
}

// ---------------------------------------------------------------- TapeLine

bool TapeDeck::level() {
  advanceTo(now());
  return schmittState_ != comparator_.invert;
}

void TapeDeck::setComparator(const hw::TapeComparator& comparator) {
  // 自适应的时间常数变了才清峰值：同一个比较器再设置一次（如软复位）不能让门限重新适应。
  if (comparator.adaptiveMs != comparator_.adaptiveMs) {
    peakPositive_ = 0;
    peakNegative_ = 0;
  }
  comparator_ = comparator;
  // 没有在播放时，数据线停在“静音”对应的状态（取反的比较器静音时读 0），不留着上一个比较器的状态。
  if (mode_ != hw::TapeMode::Playing) schmittState_ = schmitt(schmittState_, 0);
  if (mode_ == hw::TapeMode::Playing) {
    advanceTo(now());
    scanFrame_ = processed_;
    scanState_ = schmittState_;
    scheduleNextEdge();
  }
}

void TapeDeck::setEdgeListener(std::function<void(bool, std::uint32_t)> listener) {
  listener_ = std::move(listener);
  if (mode_ == hw::TapeMode::Playing) {
    advanceTo(now());
    scanFrame_ = processed_;
    scanState_ = schmittState_;
    lastEdgeFrame_ = processed_;
    scheduleNextEdge();
  }
}

void TapeDeck::drive(bool high) {
  if (mode_ == hw::TapeMode::Recording) {
    renderRecording(now());
    recordLevel_ = high;
    if (high) recordLineUsed_ = true;
  }
  if (liveOutput_ != nullptr) {
    renderLive(now());
    liveLevel_ = high;
    if (high) liveLineUsed_ = true;
    if (liveBuffer_.size() >= LIVE_FLUSH_SAMPLES) flushLive();
  }
  driven_ = high;
}

// ---------------------------------------------------------------- 录音

void TapeDeck::renderRecording(hw::MasterTime now) {
  const double elapsed = static_cast<double>(now) - recordStartTick_;
  if (elapsed <= 0) return;
  const auto due = static_cast<std::uint64_t>(std::floor(elapsed * hw::TapeSink::SAMPLE_RATE / masterHz_));
  if (due <= recordedSamples_) return;
  const std::int16_t value = !recordLineUsed_ ? std::int16_t{0} : (recordLevel_ ? RECORD_AMPLITUDE : static_cast<std::int16_t>(-RECORD_AMPLITUDE));
  recordBuffer_.insert(recordBuffer_.end(), static_cast<std::size_t>(due - recordedSamples_), value);
  recordedSamples_ = due;
}

void TapeDeck::mixRecordedAudio(const std::vector<float>& samples) {
  renderRecording(now());
  const std::size_t pending = recordBuffer_.size() - recordMixed_;
  if (pending > 0 && !samples.empty()) {
    // 机器声音的采样率高于录音：这一段时间里的机器采样平均后叠到对应的录音采样上
    const std::size_t total = samples.size();
    for (std::size_t index = 0; index < pending; ++index) {
      const std::size_t first = index * total / pending;
      const std::size_t last = std::max(first + 1, (index + 1) * total / pending);
      double sum = 0;
      for (std::size_t position = first; position < last; ++position) sum += samples[position];
      const double mixed = recordBuffer_[recordMixed_ + index] + sum / static_cast<double>(last - first) * RECORD_AUDIO_SCALE;
      recordBuffer_[recordMixed_ + index] = static_cast<std::int16_t>(std::clamp(std::lround(mixed), -32768L, 32767L));
    }
  }
  recordMixed_ = recordBuffer_.size();
  if (recordMixed_ >= RECORD_FLUSH_SAMPLES) flushRecording(false);
}

void TapeDeck::flushRecording(bool all) {
  const std::size_t count = all ? recordBuffer_.size() : recordMixed_;
  if (sink_ != nullptr && count > 0) sink_->write(recordBuffer_.data(), count);
  recordBuffer_.erase(recordBuffer_.begin(), recordBuffer_.begin() + static_cast<std::ptrdiff_t>(count));
  recordMixed_ = all ? 0 : recordMixed_ - count;
}

// ---------------------------------------------------------------- 声音

void TapeDeck::setAudioRate(unsigned rate) {
  audioRate_ = rate;
  framesPerAudioSample_ = rate == 0 ? 0.0 : static_cast<double>(FRAME_RATE) / rate;
  audioPhase_ = 0;
  audioSum_ = 0;
  audioCount_ = 0;
  audioPending_.clear();
}

void TapeDeck::mixAudio(std::vector<float>& samples) {
  advanceTo(now());
  // 实时输入的声音是电脑里本来就能听到的（或真录音机自己放的），机器不再放一遍，免得产生回音
  if (live_) audioPending_.clear();
  const std::size_t count = std::min(samples.size(), audioPending_.size());
  for (std::size_t index = 0; index < count; ++index) samples[index] += audioPending_[index];
  audioPending_.erase(audioPending_.begin(), audioPending_.begin() + static_cast<std::ptrdiff_t>(count));
  if (recording()) mixRecordedAudio(samples);
  if (liveOutput_ != nullptr) {
    renderLive(now());
    flushLive();
  }
}

// ---------------------------------------------------------------- 实时接入

void TapeDeck::setLiveInput(InputOpener opener, std::string name) {
  liveInputOpener_ = std::move(opener);
  liveInputName_ = std::move(name);
  if (scheduler_ == nullptr) return;
  endLiveInput();
  beginLiveInput();
}

void TapeDeck::setLiveOutput(OutputOpener opener) {
  liveOutputOpener_ = std::move(opener);
  if (scheduler_ == nullptr) return;
  endLiveOutput();
  beginLiveOutput();
}

void TapeDeck::stopVirtual() {
  try {
    stop();
  } catch (...) {
    // 录音文件写不完时也照常停止：stop 已经把磁带机放回空闲，调用方无法处理。
    mode_ = hw::TapeMode::Stopped;
  }
}

bool TapeDeck::startLiveRecording(std::unique_ptr<hw::TapeCaptureSink> sink) {
  if (!live_ || liveCapture_ != nullptr || sink == nullptr) return false;
  liveCapture_ = std::move(sink);
  liveRecordedFrames_ = 0;
  return true;
}

void TapeDeck::stopLiveRecording() { finishLiveRecording(); }

void TapeDeck::finishLiveRecording() {
  if (liveCapture_ == nullptr) return;
  // 先回到没在录的状态，再写完文件：写完时出错抛出异常，状态也是一致的
  const std::unique_ptr<hw::TapeCaptureSink> sink = std::move(liveCapture_);
  sink->finish();
}

void TapeDeck::beginLiveInput() {
  if (!liveInputOpener_ || live_ || scheduler_ == nullptr) return;
  std::unique_ptr<hw::TapeSource> source = liveInputOpener_();
  if (source == nullptr) return;
  // 原有的磁带收起来：录音先写完（写不完也照常收起，调用方无法处理），播放先停止
  try {
    stop();
  } catch (...) {
    mode_ = hw::TapeMode::Stopped;
  }
  stash_.valid = source_ != nullptr;
  stash_.source = std::move(source_);
  stash_.name = std::move(name_);
  stash_.buffer = std::move(buffer_);
  stash_.bufferBase = bufferBase_;
  stash_.processed = processed_;
  stash_.endOfSource = endOfSource_;
  stash_.endFrame = endFrame_;
  sink_.reset();
  source_ = std::move(source);
  name_ = liveInputName_;
  buffer_.clear();
  resetPlayback();
  live_ = true;
  startPlayback();
}

void TapeDeck::endLiveInput() {
  if (!live_) return;
  try {
    finishLiveRecording();
  } catch (...) {
    // 关闭实时输入时文件写不完也照常关闭，调用方无法处理。
  }
  if (mode_ == hw::TapeMode::Playing) {
    cancelEvent();
    mode_ = hw::TapeMode::Stopped;
  }
  live_ = false;
  source_.reset();
  name_.clear();
  resetPlayback();
  if (!stash_.valid) return;
  source_ = std::move(stash_.source);
  name_ = std::move(stash_.name);
  buffer_ = std::move(stash_.buffer);
  bufferBase_ = stash_.bufferBase;
  processed_ = stash_.processed;
  endOfSource_ = stash_.endOfSource;
  endFrame_ = stash_.endFrame;
  stash_ = Stash{};
}

void TapeDeck::beginLiveOutput() {
  if (!liveOutputOpener_ || liveOutput_ != nullptr || scheduler_ == nullptr) return;
  std::unique_ptr<hw::TapeSink> sink = liveOutputOpener_();
  if (sink == nullptr) return;
  liveOutput_ = std::move(sink);
  liveStartTick_ = static_cast<double>(now());
  liveRendered_ = 0;
  liveLevel_ = driven_;
  liveLineUsed_ = driven_;
  liveBuffer_.clear();
}

void TapeDeck::endLiveOutput() {
  if (liveOutput_ == nullptr) return;
  renderLive(now());
  flushLive();
  const std::unique_ptr<hw::TapeSink> sink = std::move(liveOutput_);
  try {
    sink->finish();
  } catch (...) {
    // 关闭声音设备时无法再报告，设备随去向一起释放。
  }
}

void TapeDeck::renderLive(hw::MasterTime now) {
  const double elapsed = static_cast<double>(now) - liveStartTick_;
  if (elapsed <= 0) return;
  const auto due = static_cast<std::uint64_t>(std::floor(elapsed * hw::TapeSink::SAMPLE_RATE / masterHz_));
  if (due <= liveRendered_) return;
  const std::int16_t value = !liveLineUsed_ ? std::int16_t{0} : (liveLevel_ ? RECORD_AMPLITUDE : static_cast<std::int16_t>(-RECORD_AMPLITUDE));
  liveBuffer_.insert(liveBuffer_.end(), static_cast<std::size_t>(due - liveRendered_), value);
  liveRendered_ = due;
}

void TapeDeck::flushLive() {
  if (liveOutput_ == nullptr || liveBuffer_.empty()) return;
  liveOutput_->write(liveBuffer_.data(), liveBuffer_.size());
  liveBuffer_.clear();
}

}  // namespace ember::logic::hardware
