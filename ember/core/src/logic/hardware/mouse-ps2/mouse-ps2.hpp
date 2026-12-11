/*
 * ------------------------------------------------------------------------
 * 名称：mouse-ps2.hpp
 * 说明：直接接在输入口线上的 PS/2 鼠标：程序自己按 PS/2 协议收发，
 *       鼠标按 CPU 周期给出时钟线与数据线的电平。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：接线：写 $4016 位 2 为 0 时主机用位 0 驱动数据线（0 把它拉低），读 $4017 位 0 得到时钟线；
 *       位 2 为 1 时主机放开数据线，读 $4017 位 0 得到数据线；读到的是线的反相（1 表示线为低）；
 *       主机从不驱动时钟线；帧的编排见 shared/ps2/ps2-protocol.hpp；
 *       主机到鼠标：主机把数据线拉低（起始位），鼠标给出 12 个时钟脉冲，在前 11 个上升沿采样一帧，
 *       第 12 个脉冲把数据线拉低作为应答；起始位、校验或停止位不对的帧丢弃；
 *       鼠标到主机：数据在时钟为高时变化，主机在下降沿读；
 *       命令：$EB 读数据，回应答 $FA 加三个字节的包（状态字节、纵向位移向上为正、横向位移）；
 *       $FF 复位，清掉还没送出的位移，回 $FA、$AA、$00；
 *       $F2 读设备号，回 $FA、$00；其他命令只回应答；
 *       状态字节：位 3 恒为 1，位 0 右键，位 1 左键，位 2 中键，位 4 与位 5 是两个位移的符号；
 *       横向位移在前的变体：包里先放横向位移（向左为正），再放纵向位移（向下为正）；
 *       每个命令都会被程序连发两次，
 *       主机新发的请求会取消还没送完的回应，取消时回应里的位移退回累积；
 *       界面的位移不是一次给完：在一帧左右的时间里按到达的时间比例放出，
 *       同一时刻到达的多个位移合并成一个窗口，使程序连读两次都能看到位移；
 *       时间都以 CPU 周期计，由调用方传入。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <initializer_list>

#include "contracts/hardware/state-stream.hpp"
#include "shared/motion/motion-accumulator.hpp"

namespace ember::logic::hardware {

/** 直接接在输入口线上的 PS/2 鼠标。 */
class MousePs2 final {
 public:
  /** 界面的按键位。 */
  static constexpr std::uint8_t BUTTON_LEFT = 0x01;
  static constexpr std::uint8_t BUTTON_RIGHT = 0x02;
  static constexpr std::uint8_t BUTTON_MIDDLE = 0x04;

  /**
   * @param xFirst 包里是否先放横向位移（向左为正）再放纵向位移（向下为正）。
   */
  explicit MousePs2(bool xFirst = false) : xFirst_(xFirst) {}

  /** 回到刚上电的样子：总线空闲，没有累积的位移，没有按键。 */
  void reset();

  /**
   * 累积界面送来的位移，记下现在的按键。
   *
   * @param dx 横向位移（正为向右）。
   * @param dy 纵向位移（正为向下）。
   * @param buttons 现在按住的按键位。
   * @param now 现在的 CPU 周期数。
   */
  void move(int dx, int dy, std::uint8_t buttons, std::uint64_t now);

  /** 写 $4016：now 是现在的 CPU 周期数。 */
  void write(std::uint8_t value, std::uint64_t now);

  /** 读 $4017 的位 0：true 表示被选的那根线为低。 */
  [[nodiscard]] bool read(std::uint64_t now);

  /** 存档：总线状态、收发的时刻与位、还没取走的位移与按键；包里的位移顺序由装配决定，不存。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("MSP2"));
    out.u8(static_cast<std::uint8_t>(state_));
    out.u8(out_);
    out.u64(requestAt_);
    out.boolean(requestPending_);
    out.u64(receiveStart_);
    out.u32(receiveNext_);
    out.u16(receiveBits_);
    out.u64(transmitStart_);
    out.u32(transmitLength_);
    out.bytes(transmitData_);
    out.i32(accumulated_.x());
    out.i32(accumulated_.y());
    out.i32(windowX_);
    out.i32(windowY_);
    out.i32(releasedX_);
    out.i32(releasedY_);
    out.u64(windowStart_);
    out.i32(replyX_);
    out.i32(replyY_);
    out.u8(buttons_);
  }

  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("MSP2"));
    const std::uint8_t state = in.u8();
    const std::uint8_t out = in.u8();
    const std::uint64_t requestAt = in.u64();
    const bool requestPending = in.boolean();
    const std::uint64_t receiveStart = in.u64();
    const std::uint32_t receiveNext = in.u32();
    const std::uint16_t receiveBits = in.u16();
    const std::uint64_t transmitStart = in.u64();
    const std::uint32_t transmitLength = in.u32();
    std::array<std::uint8_t, 4> transmitData{};
    in.bytes(transmitData);
    const int accumulatedX = in.i32();
    const int accumulatedY = in.i32();
    const int windowX = in.i32();
    const int windowY = in.i32();
    const int releasedX = in.i32();
    const int releasedY = in.i32();
    const std::uint64_t windowStart = in.u64();
    const int replyX = in.i32();
    const int replyY = in.i32();
    const std::uint8_t buttons = in.u8();
    if (state > static_cast<std::uint8_t>(State::Transmit) || transmitLength > transmitData.size() || receiveNext > MAX_RECEIVE_PULSE) {
      throw contracts::hardware::StateReader::corrupt("PS/2 鼠标的收发进度超出范围");
    }
    state_ = static_cast<State>(state);
    out_ = out;
    requestAt_ = requestAt;
    requestPending_ = requestPending;
    receiveStart_ = receiveStart;
    receiveNext_ = receiveNext;
    receiveBits_ = receiveBits;
    transmitStart_ = transmitStart;
    transmitLength_ = transmitLength;
    transmitData_ = transmitData;
    accumulated_.clear();
    accumulated_.add(accumulatedX, accumulatedY);
    windowX_ = windowX;
    windowY_ = windowY;
    releasedX_ = releasedX;
    releasedY_ = releasedY;
    windowStart_ = windowStart;
    replyX_ = replyX;
    replyY_ = replyY;
    buttons_ = buttons;
  }

 private:
  enum class State : std::uint8_t { Idle, Receive, Transmit };

  /** 读档时收命令的下一个脉冲序号的上限（一帧 12 个脉冲）。 */
  static constexpr unsigned MAX_RECEIVE_PULSE = 16;

  void releaseMovement(std::uint64_t now);
  void addMovement(int dx, int dy, std::uint64_t now);
  void clearMovement();
  /** 主机是否正用位 0 把数据线拉低（写 $4016 的位 2 与位 0 都为 0）。 */
  [[nodiscard]] bool hostHoldsDataLow() const { return (out_ & 0x05U) == 0; }
  [[nodiscard]] std::uint64_t receiveFall(unsigned index) const;
  [[nodiscard]] std::uint64_t receiveRise(unsigned index) const;
  void reply(std::uint64_t at, std::initializer_list<std::uint8_t> bytes);
  void cancelReply();
  void packReadData(std::array<std::uint8_t, 3>& packet);
  void receiveCommand(std::uint8_t command, std::uint64_t at, std::uint64_t now);
  void advance(std::uint64_t now);
  [[nodiscard]] bool isClockLow(std::uint64_t now) const;
  [[nodiscard]] bool isMouseHoldingDataLow(std::uint64_t now) const;

  /** 包里是否先放横向位移。 */
  bool xFirst_;
  /** 总线状态：空闲、收命令、发回应。 */
  State state_{State::Idle};
  /** 最近一次写 $4016 的值；上电时主机放开数据线、电平为高（位 2 与位 0 为 1）。 */
  std::uint8_t out_{0x05};
  /** 主机拉低数据线之后，鼠标开始给时钟脉冲的时刻。 */
  std::uint64_t requestAt_{0};
  /** 主机发了请求、还没到开始收的时刻。 */
  bool requestPending_{false};

  /** 收命令：第 1 个脉冲的下降沿时刻、下一个要采样的脉冲、已收到的位。 */
  std::uint64_t receiveStart_{0};
  unsigned receiveNext_{1};
  std::uint16_t receiveBits_{0};

  /** 发回应：开始的时刻、字节数与字节。 */
  std::uint64_t transmitStart_{0};
  unsigned transmitLength_{0};
  std::array<std::uint8_t, 4> transmitData_{};

  /** 已经放出、等程序来取的位移。 */
  shared::MotionAccumulator accumulated_;
  /** 最近到达的位移与它已经放出的部分、到达的时刻。 */
  int windowX_{0};
  int windowY_{0};
  int releasedX_{0};
  int releasedY_{0};
  std::uint64_t windowStart_{0};
  /** 排队的回应里带着的位移，回应被取消时退回。 */
  int replyX_{0};
  int replyY_{0};

  /** 现在按住的按键位。 */
  std::uint8_t buttons_{0};
};

}  /* namespace ember::logic::hardware */
