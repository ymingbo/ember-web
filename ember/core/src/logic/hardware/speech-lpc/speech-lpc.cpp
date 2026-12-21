/*
 * ------------------------------------------------------------------------
 * 名称：speech-lpc.cpp
 * 说明：学习机语音芯片的实现：接收缓冲、码流解析与 LPC-10 合成。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：灵童变体的合成交给 TmsSynth，其余变体用本文件的 LPC-10 合成。
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/speech-lpc/speech-lpc.hpp"

#include <cmath>

#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/scheduler-state.hpp"
#include "logic/hardware/speech-lpc/speech-lpc-tables.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::hardware {

namespace {

namespace hw = contracts::hardware;
namespace tables = speech_tables;

/** 命令字节：选 D6 码表、选 PE 码表；步步高只有一种命令字节（D6 码表）。 */
constexpr std::uint8_t COMMAND_D6 = 0x0A;
constexpr std::uint8_t COMMAND_PE = 0x0B;
constexpr std::uint8_t COMMAND_BBG = 0xD6;
/** 裕兴式写入的命令字节：复位、开始接收、半字节的标记与异或掩码。 */
constexpr std::uint8_t SCRAMBLE_RESET = 0x00;
constexpr std::uint8_t SCRAMBLE_START = 0xFF;
constexpr std::uint8_t SCRAMBLE_NIBBLE_MASK = 0xF0;
constexpr std::uint8_t SCRAMBLE_NIBBLE_TAG = 0xC0;
constexpr std::uint8_t SCRAMBLE_MASK = 0x41;
/** 邦谷式写入：高半字节为 5 的字节带一个半字节，其他值复位芯片。 */
constexpr std::uint8_t NIBBLE_COMMAND_MASK = 0xF0;
constexpr std::uint8_t NIBBLE_COMMAND_TAG = 0x50;
/** 半字节所占的低 4 位。 */
constexpr std::uint8_t NIBBLE_MASK = 0x0F;
constexpr unsigned NIBBLE_BITS = 4;
/** 一个字节的位数（邦谷变体按位数判断缓冲是否满）。 */
constexpr std::size_t BITS_PER_BYTE = 8;
/** 播放结束后，收到这个字节表示确认，重新开始。 */
constexpr std::uint8_t ACKNOWLEDGE = 0x0F;
/** 调度器事件的标记：采样的节拍是 0，复位之后的等待结束是 1。 */
constexpr std::uint32_t TAG_STARTUP = 1;
/** 状态位：缓冲未满。 */
constexpr std::uint8_t STATUS_READY = 0x80;
/** 邦谷变体的状态位：缓冲还有空位。 */
constexpr std::uint8_t STATUS_BUNG_READY = 0x40;
/** 状态低 4 位：播放结束。 */
constexpr std::uint8_t STATUS_ENDED = 0x0F;
/** 能量索引：0 是静音帧，15 是结束帧。 */
constexpr unsigned ENERGY_SILENT = 0;
constexpr unsigned ENERGY_END = 15;
/** 定点数的小数位数（Q15）。 */
constexpr unsigned FRACTION_BITS = 15;
/** 滤波器输出的限幅。 */
constexpr int FILTER_CLAMP_POSITIVE = 27500;
constexpr int FILTER_CLAMP_NEGATIVE = -(FILTER_CLAMP_POSITIVE + 1);
/** 清音激励的幅度。 */
constexpr int UNVOICED_AMPLITUDE = 1408;
/** 激励的放大倍数。 */
constexpr int EXCITATION_GAIN = 8;
/** 音高每个采样减去的步长；浊音激励表按它的 1/16 取点。 */
constexpr std::int16_t PITCH_STEP = 16;
/** 清音与静音帧的音高周期。 */
constexpr std::int16_t IDLE_PITCH_PERIOD = 0x80;
/** 输出电平的比例：满幅 16 位采样换成这个幅度（没有真机数据，按与 PSG 的相对响度估定）。 */
constexpr double VOICE_SCALE = 0.5;
/** 灵童变体：记录头的最后一个字节。 */
constexpr std::uint8_t RECORD_SYNC = 0xFC;
/** PE 码表是 TMS5220 码表放大后的值：能量乘 256、音高乘 16、反射系数乘 64。 */
constexpr int PE_ENERGY_SCALE = 256;
constexpr int PE_PITCH_SCALE = 16;
constexpr int PE_K_SCALE = 64;

std::uint8_t reverseBits(std::uint8_t value) {
  std::uint8_t result = 0;
  for (unsigned bit = 0; bit < 8; ++bit) result = static_cast<std::uint8_t>((result << 1) | ((value >> bit) & 1U));
  return result;
}

std::int16_t signed16(std::uint16_t value) { return static_cast<std::int16_t>(value); }

/** 帧里第 index 个参数：0 能量，1 音高，2 起是 K1-K10。 */
template <typename FrameType>
auto& component(FrameType& frame, std::size_t index) {
  if (index == 0) return frame.energy;
  if (index == 1) return frame.pitch;
  return frame.k[index - 2];
}

}  /* namespace */

SpeechLpc::SpeechLpc(hw::Scheduler& scheduler, double masterHz, Variant variant)
    : scheduler_(scheduler), variant_(variant), masterHz_(masterHz), ticksPerSample_(masterHz / (variant == Variant::Lingtong ? LINGTONG_SAMPLE_RATE : SAMPLE_RATE)), startupTicks_(static_cast<hw::MasterTime>(std::llround(masterHz * BUNG_STARTUP_CLOCKS / BUNG_CHIP_HZ))) {
  if (masterHz <= 0) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "语音芯片的主时钟频率必须大于 0");
  reset(true);
}

void SpeechLpc::setTiming(unsigned sampleRate, unsigned samplesPerFrame) {
  if (sampleRate == 0 || samplesPerFrame == 0) throw shared::CoreError(hw::ERROR_INVALID_ARGUMENT, "语音芯片的采样率与每帧采样数必须大于 0");
  ticksPerSample_ = masterHz_ / sampleRate;
  samplesPerFrame_ = samplesPerFrame;
}

hw::BusRead SpeechLpc::read(std::uint16_t /*address*/) {
  if (variant_ == Variant::Yuxing) return hw::driveBus(ready() ? std::uint8_t{0x00} : STATUS_READY);
  if (variant_ == Variant::Bung) return hw::driveBus(ready() ? STATUS_BUNG_READY : std::uint8_t{0x00});
  if (variant_ == Variant::Lingtong) return hw::driveBus(ready() ? STATUS_READY : std::uint8_t{0x00});
  std::uint8_t status = 0;
  if (ready()) status = static_cast<std::uint8_t>(status | STATUS_READY);
  if (ended_ || variant_ == Variant::Bbg) status = static_cast<std::uint8_t>(status | STATUS_ENDED);
  return hw::driveBus(status);
}

/**
 * 裕兴变体缓冲不到 8 个字节，灵童变体不到 9 个，
 * 邦谷变体不到 64 位且复位后的等待已过，其他变体缓冲未满。
 */
bool SpeechLpc::ready() const {
  if (variant_ == Variant::Yuxing) return count_ < YUXING_BUSY_BYTES;
  if (variant_ == Variant::Lingtong) return count_ < LINGTONG_READY_BYTES;
  if (variant_ == Variant::Bung) return !starting_ && count_ * BITS_PER_BYTE + (nibblePending_ ? NIBBLE_BITS : 0) < BUNG_BUSY_BITS;
  return count_ < FIFO_CAPACITY;
}

void SpeechLpc::write(std::uint16_t /*address*/, std::uint8_t value) {
  if (count_ >= FIFO_CAPACITY) return;
  fifo_[(head_ + count_) % fifo_.size()] = value;
  ++count_;
  settle();
  if (state_ == State::Run) scheduleTick();
}

/** 两个半字节拼成一个字节：先到的是低半字节。 */
void SpeechLpc::writeNibble(std::uint8_t nibble) {
  nibble &= NIBBLE_MASK;
  if (!nibblePending_) {
    pendingNibble_ = nibble;
    nibblePending_ = true;
    return;
  }
  nibblePending_ = false;
  write(0, static_cast<std::uint8_t>(pendingNibble_ | (nibble << NIBBLE_BITS)));
}

/** 邦谷式写入：$5x 送半字节 x，其他值复位芯片。 */
void SpeechLpc::writeNibbleCommand(std::uint8_t value) {
  if ((value & NIBBLE_COMMAND_MASK) == NIBBLE_COMMAND_TAG) {
    writeNibble(static_cast<std::uint8_t>(value & NIBBLE_MASK));
  } else {
    reset(false);
  }
}

/**
 * 裕兴式写入：$00 复位芯片，$FF 开始接收，
 * 之后的 $Cx 两个一组（先低后高）拼成字节、异或 $41 后送入；
 * 收到 $FF 时不清已收到的半字节个数：一组只送了一半就重新开始时，下一个 $Cx 当作这一组的高半字节。
 */
void SpeechLpc::writeScrambledCommand(std::uint8_t value) {
  if (value == SCRAMBLE_RESET) {
    reset(false);
  } else if (value == SCRAMBLE_START) {
    scrambleReceiving_ = true;
  } else if ((value & SCRAMBLE_NIBBLE_MASK) == SCRAMBLE_NIBBLE_TAG && scrambleReceiving_) {
    if (++scrambleNibbles_ == 1) {
      scrambleByte_ = static_cast<std::uint8_t>(value & NIBBLE_MASK);
    } else {
      scrambleByte_ = static_cast<std::uint8_t>(scrambleByte_ | ((value & NIBBLE_MASK) << NIBBLE_BITS));
      write(0, static_cast<std::uint8_t>(scrambleByte_ ^ SCRAMBLE_MASK));
      scrambleNibbles_ = 0;
    }
  }
}

void SpeechLpc::reset(bool /*power*/) {
  if (eventId_ != hw::NO_EVENT) scheduler_.cancel(eventId_);
  eventId_ = hw::NO_EVENT;
  if (startupEvent_ != hw::NO_EVENT) scheduler_.cancel(startupEvent_);
  startupEvent_ = hw::NO_EVENT;
  head_ = 0;
  count_ = 0;
  nibblePending_ = false;
  scrambleReceiving_ = false;
  scrambleNibbles_ = 0;
  scrambleByte_ = 0;
  state_ = State::Startup;
  ended_ = false;
  useD6Tables_ = true;
  framesSynthesized_ = 0;
  seekSync_ = variant_ == Variant::Lingtong;
  restartSynth();
  emitLevel(0);
  /* 邦谷变体：复位之后先等一段时间才开始读码流。 */
  starting_ = variant_ == Variant::Bung;
  if (starting_) startupEvent_ = scheduler_.scheduleAt(scheduler_.now() + startupTicks_, *this, TAG_STARTUP);
}

void SpeechLpc::restartSynth() {
  bitCache_ = 0;
  bitsLeft_ = 0;
  preloaded_ = 0;
  waitingNextFrame_ = false;
  previous_ = Frame{};
  current_ = Frame{};
  next_ = Frame{};
  needInterpolation_ = false;
  randomSeed_ = -1;
  currentPitch_ = 0;
  sampleIndex_ = 0;
  filterState_.fill(0);
  output_ = 0;
  tms_.reset();
}

void SpeechLpc::fifoPop() {
  head_ = (head_ + 1) % fifo_.size();
  --count_;
}

void SpeechLpc::emitLevel(double level) {
  if (level == lastLevel_) return;
  lastLevel_ = level;
  if (onLevel) onLevel(level);
}

void SpeechLpc::scheduleTick() {
  if (eventId_ != hw::NO_EVENT) return;
  nextTickAt_ = static_cast<double>(scheduler_.now()) + ticksPerSample_;
  eventId_ = scheduler_.scheduleAt(static_cast<hw::MasterTime>(std::llround(nextTickAt_)), *this, 0);
}

void SpeechLpc::onEvent(hw::MasterTime /*when*/, std::uint32_t tag) {
  if (tag == TAG_STARTUP) {
    startupEvent_ = hw::NO_EVENT;
    starting_ = false;
    settle();
    if (state_ == State::Run) scheduleTick();
    return;
  }
  eventId_ = hw::NO_EVENT;
  if (state_ != State::Run) return;
  if (!waitingNextFrame_) {
    if (variant_ == Variant::Lingtong) output_ = static_cast<std::int16_t>(tms_.sample());
    else synthesizeSample();
    emitLevel(output_ / 32768.0 * VOICE_SCALE);
    if (++sampleIndex_ >= samplesPerFrame_) {
      ++framesSynthesized_;
      previous_ = next_;
      current_ = next_;
      waitingNextFrame_ = true;
    }
  } else {
    emitLevel(0);
  }
  settle();
  if (state_ != State::Run) return;
  nextTickAt_ += ticksPerSample_;
  eventId_ = scheduler_.scheduleAt(static_cast<hw::MasterTime>(std::llround(nextTickAt_)), *this, 0);
}

void SpeechLpc::finishStream() {
  bitCache_ = 0;
  bitsLeft_ = 0;
  waitingNextFrame_ = false;
  emitLevel(0);
  if (plainStream()) {
    /* 没有确认字节：丢掉当前字节的剩余位，下一段紧接着开始。 */
    preloaded_ = 0;
    state_ = State::Preload;
    /* 灵童变体的下一段在下一条记录头之后，合成器从静音重新开始。 */
    if (variant_ == Variant::Lingtong) {
      seekSync_ = true;
      restartSynth();
    }
    return;
  }
  state_ = State::Finished;
  ended_ = true;
}

void SpeechLpc::settle() {
  if (starting_) return;
  for (;;) {
    switch (state_) {
      case State::Startup: {
        if (plainStream()) {
          /* 没有命令字节：直接按 PE 码表读帧。 */
          useD6Tables_ = false;
          preloaded_ = 0;
          state_ = State::Preload;
          break;
        }
        if (count_ == 0) return;
        const std::uint8_t command = fifoAt(0);
        fifoPop();
        if (variant_ == Variant::Bbg) {
          if (command == COMMAND_BBG) {
            useD6Tables_ = true;
            preloaded_ = 0;
            state_ = State::Preload;
          }
        } else if (command == COMMAND_D6 || command == COMMAND_PE) {
          useD6Tables_ = command == COMMAND_D6;
          preloaded_ = 0;
          state_ = State::Preload;
        }
        break;
      }
      case State::Preload: {
        if (seekSync_ && !skipRecordHeader()) return;
        const FrameResult result = tryReadFrame(preloaded_ == 0 ? previous_ : next_, previous_);
        if (result == FrameResult::NeedMoreData) return;
        if (result == FrameResult::EndOfStream) {
          finishStream();
          break;
        }
        /* 灵童变体从第一帧就开始合成：目标就是这一帧。 */
        if (variant_ == Variant::Lingtong && preloaded_ == 0) {
          next_ = previous_;
          preloaded_ = 1;
          beginTmsFrame(next_);
        }
        if (++preloaded_ == 2) {
          current_ = previous_;
          updateInterpolation();
          sampleIndex_ = 0;
          currentPitch_ = 0;
          waitingNextFrame_ = false;
          state_ = State::Run;
        }
        break;
      }
      case State::Run: {
        if (!waitingNextFrame_) return;
        const FrameResult result = tryReadFrame(next_, previous_);
        if (result == FrameResult::NeedMoreData) return;
        if (result == FrameResult::EndOfStream) {
          finishStream();
          break;
        }
        updateInterpolation();
        if (variant_ == Variant::Lingtong) beginTmsFrame(next_);
        waitingNextFrame_ = false;
        sampleIndex_ = 0;
        return;
      }
      case State::Finished: {
        if (count_ == 0) return;
        const std::uint8_t byte = fifoAt(0);
        fifoPop();
        if (byte == ACKNOWLEDGE && variant_ == Variant::Subor) {
          head_ = 0;
          count_ = 0;
          restartSynth();
          ended_ = false;
          state_ = State::Startup;
        }
        break;
      }
    }
  }
}

SpeechLpc::FrameResult SpeechLpc::tryReadFrame(Frame& destination, const Frame& reference) {
  std::uint32_t cache = bitCache_;
  unsigned bitsLeft = bitsLeft_;
  std::size_t used = 0;
  bool starved = false;
  /* 取 count 位（高位在前），字节按位反序使用；字节不够时记下 starved，返回 0。 */
  const auto take = [&](unsigned count) -> unsigned {
    while (bitsLeft < count) {
      if (used >= count_) {
        starved = true;
        return 0;
      }
      cache = (cache << 8) | reverseBits(fifoAt(used++));
      bitsLeft += 8;
    }
    const unsigned value = (cache >> (bitsLeft - count)) & ((1U << count) - 1U);
    bitsLeft -= count;
    cache &= (1U << bitsLeft) - 1U;
    return value;
  };

  const bool d6 = useD6Tables_;
  Frame frame{};
  FrameResult result = FrameResult::Decoded;
  const unsigned energyIndex = take(4);
  if (energyIndex == ENERGY_SILENT) {
    /* 静音帧：全部参数为 0，不再读后面的位；灵童变体保留上一帧的音高与反射系数。 */
    if (variant_ == Variant::Lingtong) {
      frame = reference;
      frame.energy = 0;
    }
  } else if (energyIndex == ENERGY_END) {
    result = FrameResult::EndOfStream;
  } else {
    const unsigned repeat = take(1);
    const unsigned pitchIndex = take(d6 ? 7 : 6);
    frame.energy = d6 ? signed16(tables::D6_ENERGY[energyIndex]) : tables::PE_ENERGY[energyIndex];
    frame.pitch = d6 ? signed16(tables::D6_PITCH[pitchIndex]) : tables::PE_PITCH[pitchIndex];
    if (repeat != 0) {
      for (std::size_t index = 0; index < 4; ++index) frame.k[index] = reference.k[index];
    } else {
      const unsigned k1 = take(d6 ? 6 : 5);
      const unsigned k2 = take(d6 ? 6 : 5);
      const unsigned k3 = take(d6 ? 5 : 4);
      const unsigned k4 = take(d6 ? 5 : 4);
      frame.k[0] = d6 ? signed16(tables::D6_K1[k1]) : tables::PE_K1[k1];
      frame.k[1] = d6 ? signed16(tables::D6_K2[k2]) : tables::PE_K2[k2];
      frame.k[2] = d6 ? signed16(tables::D6_K3[k3]) : tables::PE_K3[k3];
      frame.k[3] = d6 ? signed16(tables::D6_K4[k4]) : tables::PE_K4[k4];
    }
    if (pitchIndex == 0) {
      /* 清音帧：K5-K10 为 0。 */
    } else if (repeat != 0) {
      frame.k = reference.k;
    } else {
      const unsigned k5 = take(4);
      const unsigned k6 = take(4);
      const unsigned k7 = take(4);
      const unsigned k8 = take(3);
      const unsigned k9 = take(3);
      const unsigned k10 = take(3);
      frame.k[4] = d6 ? signed16(tables::D6_K5[k5]) : tables::PE_K5[k5];
      frame.k[5] = d6 ? signed16(tables::D6_K6[k6]) : tables::PE_K6[k6];
      frame.k[6] = d6 ? signed16(tables::D6_K7[k7]) : tables::PE_K7[k7];
      frame.k[7] = d6 ? signed16(tables::D6_K8[k8]) : tables::PE_K8[k8];
      frame.k[8] = d6 ? signed16(tables::D6_K9[k9]) : tables::PE_K9[k9];
      frame.k[9] = d6 ? signed16(tables::D6_K10[k10]) : tables::PE_K10[k10];
    }
  }
  if (starved) return FrameResult::NeedMoreData;

  for (std::size_t index = 0; index < used; ++index) fifoPop();
  bitCache_ = cache;
  bitsLeft_ = bitsLeft;
  if (result == FrameResult::EndOfStream) return result;
  destination = frame;
  return FrameResult::Decoded;
}

/** 灵童变体：一条记录开头到 $FC 为止的字节都是记录头，丢掉；缓冲里没有 $FC 时全部丢掉。 */
bool SpeechLpc::skipRecordHeader() {
  while (count_ > 0) {
    const std::uint8_t byte = fifoAt(0);
    fifoPop();
    if (byte == RECORD_SYNC) {
      seekSync_ = false;
      return true;
    }
  }
  return false;
}

/** PE 码表的值除以放大倍数就是芯片自己的单位。 */
void SpeechLpc::beginTmsFrame(const Frame& frame) {
  TmsSynth::Target target;
  target.energy = frame.energy / PE_ENERGY_SCALE;
  target.pitch = frame.pitch / PE_PITCH_SCALE;
  for (std::size_t index = 0; index < ORDER; ++index) target.k[index] = frame.k[index] / PE_K_SCALE;
  tms_.beginFrame(target);
}

void SpeechLpc::updateInterpolation() {
  needInterpolation_ = true;
  if (previous_.energy == 0) {
    if (next_.pitch == 0 && next_.energy != 0) needInterpolation_ = false;
  } else if (previous_.pitch != 0) {
    if (next_.pitch == 0 && next_.energy != 0) needInterpolation_ = false;
  } else if (next_.pitch != 0) {
    needInterpolation_ = false;
  }
}

std::int16_t SpeechLpc::reloadPitch() {
  std::int16_t pitch = currentPitch_;
  if (needInterpolation_) {
    const int ratio = static_cast<int>((sampleIndex_ << FRACTION_BITS) / samplesPerFrame_);
    for (std::size_t index = 0; index < ORDER + 2; ++index) {
      const std::int16_t from = component(previous_, index);
      auto difference = static_cast<std::int16_t>(component(next_, index) - from);
      difference = static_cast<std::int16_t>((difference * ratio) >> FRACTION_BITS);
      component(current_, index) = static_cast<std::int16_t>(difference + from);
    }
    pitch = static_cast<std::int16_t>(pitch + current_.pitch);
    if (pitch > 0) return pitch;
  }
  if (current_.pitch != 0) return static_cast<std::int16_t>(pitch + current_.pitch);
  return IDLE_PITCH_PERIOD;
}

bool SpeechLpc::nextRandomBit() {
  const auto seed = static_cast<std::int16_t>(randomSeed_ << 1);
  const int bit = ((seed >> 12) ^ (seed >> 13)) & 1;
  randomSeed_ = static_cast<std::int16_t>(seed | bit);
  return bit != 0;
}

void SpeechLpc::runFilter() {
  int sample = output_;
  for (std::size_t step = 0; step < ORDER; ++step) {
    const std::size_t index = ORDER - 1 - step;
    sample -= (current_.k[index] * filterState_[index]) >> FRACTION_BITS;
    if (sample > FILTER_CLAMP_POSITIVE) sample = FILTER_CLAMP_POSITIVE;
    else if (sample < FILTER_CLAMP_NEGATIVE) sample = FILTER_CLAMP_NEGATIVE;
    filterState_[index + 1] = static_cast<std::int16_t>(filterState_[index] + ((sample * current_.k[index]) >> FRACTION_BITS));
  }
  output_ = static_cast<std::int16_t>(sample);
  filterState_[0] = output_;
}

void SpeechLpc::synthesizeSample() {
  currentPitch_ = static_cast<std::int16_t>(currentPitch_ - PITCH_STEP);
  if (currentPitch_ < 0) currentPitch_ = reloadPitch();

  int excitation = 0;
  if (current_.pitch == 0) {
    if (current_.energy != 0) excitation = ((nextRandomBit() ? UNVOICED_AMPLITUDE : -UNVOICED_AMPLITUDE) * current_.energy) >> FRACTION_BITS;
  } else if (currentPitch_ >= 0 && static_cast<std::size_t>(currentPitch_) < tables::VOICED_EXCITATION.size()) {
    excitation = (tables::VOICED_EXCITATION[static_cast<std::size_t>(currentPitch_)] * current_.energy) >> FRACTION_BITS;
  }
  output_ = static_cast<std::int16_t>(excitation * EXCITATION_GAIN);
  runFilter();
}

// ---------------------------------------------------------------- 存档

namespace {

void saveSpeechFrame(hw::StateWriter& out, std::int16_t energy, std::int16_t pitch, const std::array<std::int16_t, SpeechLpc::ORDER>& k) {
  out.u16(static_cast<std::uint16_t>(energy));
  out.u16(static_cast<std::uint16_t>(pitch));
  for (const std::int16_t value : k) out.u16(static_cast<std::uint16_t>(value));
}

void loadSpeechFrame(hw::StateReader& in, std::int16_t& energy, std::int16_t& pitch, std::array<std::int16_t, SpeechLpc::ORDER>& k) {
  energy = static_cast<std::int16_t>(in.u16());
  pitch = static_cast<std::int16_t>(in.u16());
  for (std::int16_t& value : k) value = static_cast<std::int16_t>(in.u16());
}

}  // namespace

void SpeechLpc::saveState(hw::StateWriter& out) const {
  out.section(hw::stateTag("LPC_"));
  out.u8(static_cast<std::uint8_t>(variant_));
  out.f64(nextTickAt_);
  hw::saveEvent(out, scheduler_, eventId_);
  out.bytes(fifo_);
  out.u64(head_);
  out.u64(count_);
  out.u8(static_cast<std::uint8_t>(state_));
  out.boolean(ended_);
  out.boolean(useD6Tables_);
  out.u32(bitCache_);
  out.u32(bitsLeft_);
  out.u32(preloaded_);
  out.boolean(waitingNextFrame_);
  out.boolean(nibblePending_);
  out.u8(pendingNibble_);
  out.boolean(scrambleReceiving_);
  out.u32(scrambleNibbles_);
  out.u8(scrambleByte_);
  out.boolean(starting_);
  hw::saveEvent(out, scheduler_, startupEvent_);
  out.boolean(seekSync_);
  tms_.saveState(out);
  saveSpeechFrame(out, previous_.energy, previous_.pitch, previous_.k);
  saveSpeechFrame(out, current_.energy, current_.pitch, current_.k);
  saveSpeechFrame(out, next_.energy, next_.pitch, next_.k);
  out.boolean(needInterpolation_);
  out.u16(static_cast<std::uint16_t>(randomSeed_));
  out.u16(static_cast<std::uint16_t>(currentPitch_));
  out.u32(sampleIndex_);
  for (const std::int16_t value : filterState_) out.u16(static_cast<std::uint16_t>(value));
  out.u16(static_cast<std::uint16_t>(output_));
  out.f64(lastLevel_);
  out.u64(framesSynthesized_);
}

void SpeechLpc::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("LPC_"));
  if (in.u8() != static_cast<std::uint8_t>(variant_)) throw hw::StateReader::corrupt("语音芯片的接线变体与存档不同");
  nextTickAt_ = in.f64();
  eventId_ = hw::loadEvent(in, scheduler_, *this);
  in.bytes(fifo_);
  head_ = static_cast<std::size_t>(in.u64());
  count_ = static_cast<std::size_t>(in.u64());
  if (head_ >= fifo_.size() || count_ > FIFO_CAPACITY) throw hw::StateReader::corrupt("语音芯片的接收缓冲超出范围");
  const std::uint8_t state = in.u8();
  if (state > static_cast<std::uint8_t>(State::Finished)) throw hw::StateReader::corrupt("语音芯片的状态超出范围");
  state_ = static_cast<State>(state);
  ended_ = in.boolean();
  useD6Tables_ = in.boolean();
  bitCache_ = in.u32();
  bitsLeft_ = in.u32();
  if (bitsLeft_ > 32) throw hw::StateReader::corrupt("语音芯片的位缓存超出范围");
  preloaded_ = in.u32();
  waitingNextFrame_ = in.boolean();
  nibblePending_ = in.boolean();
  pendingNibble_ = in.u8();
  scrambleReceiving_ = in.boolean();
  scrambleNibbles_ = in.u32();
  scrambleByte_ = in.u8();
  starting_ = in.boolean();
  startupEvent_ = hw::loadEvent(in, scheduler_, *this);
  seekSync_ = in.boolean();
  tms_.loadState(in);
  loadSpeechFrame(in, previous_.energy, previous_.pitch, previous_.k);
  loadSpeechFrame(in, current_.energy, current_.pitch, current_.k);
  loadSpeechFrame(in, next_.energy, next_.pitch, next_.k);
  needInterpolation_ = in.boolean();
  randomSeed_ = static_cast<std::int16_t>(in.u16());
  currentPitch_ = static_cast<std::int16_t>(in.u16());
  sampleIndex_ = in.u32();
  for (std::int16_t& value : filterState_) value = static_cast<std::int16_t>(in.u16());
  output_ = static_cast<std::int16_t>(in.u16());
  lastLevel_ = in.f64();
  framesSynthesized_ = in.u64();
}

}  /* namespace ember::logic::hardware */
