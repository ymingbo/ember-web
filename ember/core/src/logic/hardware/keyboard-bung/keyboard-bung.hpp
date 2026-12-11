/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-bung.hpp
 * 说明：邦谷学习机的 AT 键盘接口：主机用两根线（数据与时钟）
 *       与 PS/2 式键盘通信，键盘自己产生时钟；物理键位（KeyboardEvent.code）
 *       到扫描码的映射、扫描码集 2 的编码、按键检测与重复、键盘命令的应答。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：线：主机写控制寄存器，位 0 是主机驱动的数据线，
 *       位 1 是主机驱动的时钟线，位 2-5 是软件自己的标志；读状态时位 7、6 恒为 1，
 *       位 5-2 是控制寄存器上次写入的值，位 1、0 是键盘驱动的时钟与数据线；
 *       主机发命令：先把时钟拉低、数据保持高（请求发送），再放开时钟、
 *       数据拉低（起始位），之后键盘每隔半个周期翻转一次时钟，
 *       上升沿采样主机的数据位（8 位数据低位在先，再是奇校验位与停止位），
 *       最后键盘拉低数据线应答；键盘发字节：主机把两根线都放开（控制寄存器低 2 位为 3）
 *       且队列里有字节时，键盘翻转时钟，起始位的下降沿取走队首的字节，
 *       随后每个下降沿送出一位（8 位数据低位在先，再是奇校验位与停止位）；
 *       半个周期是 64 个 CPU 周期；空闲时两根线都是高电平，主机把时钟线拉低时读到低，
 *       放开后要等半个周期才升回高（主机放开后马上读状态，读到的还是低）；
 *       中断请求：键盘有按键事件时置位，读状态或读中断状态时清除；
 *       请求是否送到 CPU 的 IRQ 线由主板决定（requestChanged 回调）；
 *       命令：$FF 复位（清空发送队列，应答 $FA、$AA），$EE 回 $EE，
 *       $F3 带一个参数字节，两个字节都到了应答 $FA，其他命令只弹出、不应答；
 *       按键：每帧检测一次（pollFrame，一帧 20 毫秒），按下发扫描码，松开发 $F0 加扫描码，
 *       按住超过 500 毫秒后每 100 毫秒重发一次（先发扫描码，再发松开的两个字节，修饰键不重复）；
 *       有的软盘不要松开码也不要重复（pollFrame 的 releaseCodes 为假）；
 *       方向键与编辑键借用小键盘的码，不加前缀。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string_view>

#include "contracts/hardware/scheduler-state.hpp"
#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::logic::hardware {

/** 邦谷的 AT 键盘接口。 */
class KeyboardBung final : public contracts::hardware::EventListener {
 public:
  /** 半个时钟周期占多少个 CPU 周期。 */
  static constexpr unsigned HALF_PERIOD_CYCLES = 64;
  /** 按住的键多少毫秒后开始重复，之后每隔多少毫秒重复一次；一帧占多少毫秒。 */
  static constexpr unsigned REPEAT_DELAY_MS = 500;
  static constexpr unsigned REPEAT_PERIOD_MS = 100;
  static constexpr unsigned FRAME_MS = 20;
  /** 键盘发送队列的容量。 */
  static constexpr std::size_t QUEUE_CAPACITY = 64;

  /**
   * @param scheduler 调度器：时钟的翻转靠它的事件。
   * @param cpuCycleTicks 一个 CPU 周期占的主时钟周期数，必须大于 0。
   * @param halfPeriodCycles 半个时钟周期占多少个 CPU 周期；读键盘时钟的循环较慢的机器要用更长的值。
   */
  KeyboardBung(contracts::hardware::Scheduler& scheduler, contracts::hardware::MasterTime cpuCycleTicks, unsigned halfPeriodCycles = HALF_PERIOD_CYCLES);

  KeyboardBung(const KeyboardBung&) = delete;
  KeyboardBung& operator=(const KeyboardBung&) = delete;

  /** 复位：线、状态机与两个队列回到初值；上电时全部键松开。 */
  void reset(bool power);

  /**
   * 物理键位（KeyboardEvent.code）对应的扫描码：
   * 码集 1 的按下码（与 DirectInput 的键码一致），扩展键加 $80；没有对应的键返回空。
   */
  [[nodiscard]] static std::optional<std::uint8_t> scanCodeFor(std::string_view code);

  /** 设置一个键的状态（扫描码见 scanCodeFor）；键盘在下一次 pollFrame 才报告。 */
  void setKey(std::uint8_t scanCode, bool down);

  /** 主机写控制寄存器。 */
  void writeControl(std::uint8_t value);
  /** 主机读状态：同时清除中断请求。 */
  std::uint8_t readStatus();
  /** 状态寄存器现在的值（不清除中断请求）。 */
  [[nodiscard]] std::uint8_t status() const;
  /** 清除中断请求（读中断状态时）。 */
  void clearRequest();
  /** 键盘现在是否在请求中断。 */
  [[nodiscard]] bool requesting() const { return raise_; }

  /** 每帧调用一次：检测按键变化并报告；releaseCodes 为假时不报松开与重复。 */
  void pollFrame(bool releaseCodes);

  /** 中断请求变化时调用，参数是新的请求状态。 */
  std::function<void(bool)> requestChanged;
  /**
   * 按下或重复一个键时调用，参数是这个键的码集 1 按下码（扩展键加 $80）；返回真且没有 Shift 按着时，
   * 在这个键前后各发一个左 Shift 的按下与松开码（系统程序开着 NumLock 时光标键要带着 Shift 才是光标键）。
   */
  std::function<bool(std::uint8_t)> fakeShiftWanted;

  /* 测试与调试用 */
  [[nodiscard]] std::size_t queued() const { return sendQueue_.size(); }
  [[nodiscard]] std::uint8_t state() const { return state_; }
  [[nodiscard]] std::uint8_t control() const { return control_; }
  [[nodiscard]] bool clockLine() const { return clock_; }
  [[nodiscard]] bool dataLine() const { return data_; }

  void onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) override;

  /**
   * 存档：线与状态机、两个队列、每个键的状态与等待中的事件；
   * 中断请求的回调不触发，中断线的电平由中断线自己存。
   */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("KBBU"));
    out.u8(control_);
    out.boolean(clock_);
    out.boolean(data_);
    out.u8(state_);
    out.u8(latch_);
    out.u16(frame_);
    out.boolean(raise_);
    out.i64(lastToggle_);
    out.u32(static_cast<std::uint32_t>(sendQueue_.size()));
    for (const std::uint8_t value : sendQueue_) out.u8(value);
    out.u32(static_cast<std::uint32_t>(receiveQueue_.size()));
    for (const std::uint8_t value : receiveQueue_) out.u8(value);
    contracts::hardware::saveEvent(out, scheduler_, halfEvent_);
    for (const bool value : down_) out.boolean(value);
    for (const bool value : current_) out.boolean(value);
    for (const bool value : previous_) out.boolean(value);
    for (const std::uint32_t value : holdTime_) out.u32(value);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("KBBU"));
    control_ = in.u8();
    clock_ = in.boolean();
    data_ = in.boolean();
    state_ = in.u8();
    if (state_ > STATE_SEND_STOP) throw contracts::hardware::StateReader::corrupt("键盘接口的状态超出范围");
    latch_ = in.u8();
    frame_ = in.u16();
    raise_ = in.boolean();
    lastToggle_ = in.i64();
    sendQueue_.clear();
    for (std::uint32_t count = in.count(QUEUE_CAPACITY); count > 0; --count) sendQueue_.push_back(in.u8());
    receiveQueue_.clear();
    for (std::uint32_t count = in.count(QUEUE_CAPACITY); count > 0; --count) receiveQueue_.push_back(in.u8());
    halfEvent_ = contracts::hardware::loadEvent(in, scheduler_, *this);
    for (bool& value : down_) value = in.boolean();
    for (bool& value : current_) value = in.boolean();
    for (bool& value : previous_) value = in.boolean();
    for (std::uint32_t& value : holdTime_) value = in.u32();
  }

 private:
  /* 状态机的状态：收与发各自按帧的 11 位顺序排列。 */
  static constexpr std::uint8_t STATE_IDLE = 0;
  static constexpr std::uint8_t STATE_RECEIVE_REQUEST = 1;
  static constexpr std::uint8_t STATE_RECEIVE_START = 2;
  static constexpr std::uint8_t STATE_RECEIVE_STOP = 12;
  static constexpr std::uint8_t STATE_RECEIVE_ACK = 13;
  static constexpr std::uint8_t STATE_SEND_START = 14;
  static constexpr std::uint8_t STATE_SEND_STOP = 24;

  /** 按键事件的种类。 */
  enum class KeyEvent : std::uint8_t { Down, Up, Hold };

  /** 主机请求发送：时钟拉低、数据保持高。 */
  [[nodiscard]] bool requestToSend() const { return (control_ & 1U) != 0 && (control_ & 2U) == 0; }
  /** 主机放开两根线。 */
  [[nodiscard]] bool released() const { return (control_ & 3U) == 3U; }

  /** 不需要等半个周期的转移：每次主机写控制寄存器、队列有新字节、翻转时钟之后都要走一遍。 */
  void settle();
  /** 翻转一次时钟并处理这次边沿。 */
  void toggleClock();
  void handleRisingEdge();
  void handleFallingEdge();
  /** 开始收或发：时钟拉低后立刻翻转一次。 */
  void beginTransfer(std::uint8_t state);
  /** 处理主机送来的命令字节。 */
  void processHostCommands();
  /** 需要等半个周期的状态登记事件，不需要时取消。 */
  void arm();
  void setRequest(bool raise);
  void push(std::uint8_t value);
  /** 报告一个按键事件。 */
  void reportKey(std::uint8_t keyCode, KeyEvent event);

  contracts::hardware::Scheduler& scheduler_;
  contracts::hardware::MasterTime halfTicks_;

  std::uint8_t control_{0x03};
  bool clock_{false};
  bool data_{false};
  std::uint8_t state_{STATE_IDLE};
  /** 正在发送的字节。 */
  std::uint8_t latch_{0};
  /** 正在接收的一帧：位 n 是帧的第 n 位。 */
  std::uint16_t frame_{0};
  bool raise_{false};
  /** 最近一次时钟翻转的时刻：下一次翻转在它之后半个周期。 */
  contracts::hardware::MasterTime lastToggle_{0};
  std::deque<std::uint8_t> sendQueue_;
  std::deque<std::uint8_t> receiveQueue_;
  contracts::hardware::EventId halfEvent_{contracts::hardware::NO_EVENT};

  std::array<bool, 256> down_{};
  std::array<bool, 256> current_{};
  std::array<bool, 256> previous_{};
  std::array<std::uint32_t, 256> holdTime_{};
};

}  /* namespace ember::logic::hardware */
