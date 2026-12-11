/*
 * ------------------------------------------------------------------------
 * 名称：mouse-ps2-test.cpp
 * 说明：直接接在输入口线上的 PS/2 鼠标的测试：测试里的主机像真实程序那样轮询时钟线，
 *       在时钟为低时换数据位、在下降沿读数据位；核对应答、三字节的包、X 先的变体、
 *       读设备号、复位、校验错的帧被丢弃、起始位之后放开数据线就放弃，
 *       以及被新请求取消的回应把位移退回。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：主机每 14 个 CPU 周期读一次口线，与程序等边沿的循环相当；
 *       测试不使用鼠标实现里的时序常量，只按线的电平收发。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

#include "logic/hardware/mouse-ps2/mouse-ps2.hpp"
#include "shared/ps2/ps2-protocol.hpp"

namespace {

using ember::logic::hardware::MousePs2;
namespace ps2 = ember::shared::ps2;

/** 主机读一次口线所用的 CPU 周期数。 */
constexpr std::uint64_t POLL = 14;
/** 等一个边沿最多等的 CPU 周期数，超过算失败。 */
constexpr std::uint64_t TIMEOUT = 20000;
/** 写 $4016 的值：主机拉低数据线并读时钟线、放开数据线并读时钟线、放开数据线并读数据线。 */
constexpr std::uint8_t DRIVE_LOW = 0x00;
constexpr std::uint8_t READ_CLOCK = 0x01;
constexpr std::uint8_t READ_DATA = 0x05;
/** 收字节失败时的返回值：校验不对、等不到时钟。 */
constexpr unsigned BAD_FRAME = 0x100;
constexpr unsigned NO_CLOCK = 0x200;

/** 按线的电平收发的主机。 */
class Host {
 public:
  Host(MousePs2& mouse, std::uint64_t start) : mouse_(mouse), now_(start) {}

  /** 把时间推到 time（不早于现在）。 */
  void waitUntil(std::uint64_t time) { now_ = std::max(now_, time); }

  /** 写 $4016。 */
  void drive(std::uint8_t value) { mouse_.write(value, now_); }

  /** 轮询被选的线，直到它的电平是 low（true 表示线为低）；等不到返回 false。 */
  bool waitLine(bool low) {
    for (const std::uint64_t end = now_ + TIMEOUT; now_ < end; now_ += POLL) {
      if (mouse_.read(now_) == low) return true;
    }
    return false;
  }

  /**
   * 发一个命令：拉低数据线，在每个时钟的低电平段换下一位，最后读数据线等应答。
   *
   * @return 看到鼠标把数据线拉低作为应答时为 true。
   */
  bool send(std::uint8_t command, bool goodParity = true) {
    unsigned ones = 0;
    for (unsigned bit = 0; bit < 8; ++bit) ones += (command >> bit) & 1U;
    const bool parity = ((ones & 1U) == 0) == goodParity;
    std::array<bool, ps2::FRAME_BITS> bits{};
    for (unsigned bit = 0; bit < 8; ++bit) bits[bit + 1] = ((command >> bit) & 1U) != 0;
    bits[9] = parity;
    bits[10] = true;
    drive(DRIVE_LOW);
    for (const bool bit : bits) {
      if (!waitLine(true)) return false;
      drive(bit ? READ_CLOCK : DRIVE_LOW);
      if (!waitLine(false)) return false;
    }
    drive(READ_DATA);
    return waitLine(true) && waitLine(false);
  }

  /** 收一个字节：在每个时钟的下降沿读数据线；校验不对返回 BAD_FRAME，等不到时钟返回 NO_CLOCK。 */
  unsigned receive() {
    std::uint16_t frame = 0;
    for (unsigned bit = 0; bit < ps2::FRAME_BITS; ++bit) {
      drive(READ_CLOCK);
      if (!waitLine(true)) return NO_CLOCK;
      drive(READ_DATA);
      if (!mouse_.read(now_)) frame = static_cast<std::uint16_t>(frame | (1U << bit));
      drive(READ_CLOCK);
      if (!waitLine(false)) return NO_CLOCK;
    }
    const std::optional<std::uint8_t> value = ps2::decodeFrame(frame);
    return value ? *value : BAD_FRAME;
  }

  /** 在 cycles 个 CPU 周期里时钟线一直为高。 */
  bool clockStaysHigh(std::uint64_t cycles) {
    drive(READ_CLOCK);
    for (const std::uint64_t end = now_ + cycles; now_ < end; now_ += POLL) {
      if (mouse_.read(now_)) return false;
    }
    return true;
  }

  [[nodiscard]] std::uint64_t now() const { return now_; }

 private:
  MousePs2& mouse_;
  std::uint64_t now_;
};

TEST(MousePs2, ReadDataAnswersWithAcknowledgeAndAThreeByteTheStatusByteTheYCountAndTheXCount) {
  MousePs2 mouse;
  mouse.move(20, 10, MousePs2::BUTTON_LEFT, 0);
  Host host(mouse, 40000);
  ASSERT_TRUE(host.send(0xEB)) << "第 12 个时钟脉冲里数据线被拉低作为应答";
  EXPECT_EQ(host.receive(), 0xFAU) << "应答";
  EXPECT_EQ(host.receive(), 0x1AU) << "状态字节：位 3、左键位 1、纵向计数为负（向下）的符号位 4";
  EXPECT_EQ(host.receive(), 0xF6U) << "纵向计数向上为正，向下 10 就是 -10";
  EXPECT_EQ(host.receive(), 20U) << "横向计数";
}

TEST(MousePs2, TheXFirstVariantSendsTheNegatedXCountFirstThenTheNegatedYCount) {
  MousePs2 mouse(true);
  mouse.move(20, 10, MousePs2::BUTTON_RIGHT, 0);
  Host host(mouse, 40000);
  ASSERT_TRUE(host.send(0xEB));
  EXPECT_EQ(host.receive(), 0xFAU);
  EXPECT_EQ(host.receive(), 0x19U) << "状态字节：位 3、右键位 0、第一个计数为负的符号位 4";
  EXPECT_EQ(host.receive(), 0xECU) << "先放横向计数取反，-20";
  EXPECT_EQ(host.receive(), 10U) << "再放纵向计数取反，+10";
}

TEST(MousePs2, ResetAnswersWithAcknowledgeThePowerOnResultAndTheDeviceNumber) {
  MousePs2 mouse;
  Host host(mouse, 1000);
  ASSERT_TRUE(host.send(0xFF));
  EXPECT_EQ(host.receive(), 0xFAU);
  EXPECT_EQ(host.receive(), 0xAAU);
  EXPECT_EQ(host.receive(), 0x00U);
}

TEST(MousePs2, GetDeviceIdAnswersWithAcknowledgeAndTheDeviceNumber) {
  MousePs2 mouse;
  Host host(mouse, 1000);
  ASSERT_TRUE(host.send(0xF2));
  EXPECT_EQ(host.receive(), 0xFAU);
  EXPECT_EQ(host.receive(), 0x00U);
  EXPECT_TRUE(host.clockStaysHigh(5000)) << "两个字节之后没有别的回应";
}

TEST(MousePs2, ResetDropsTheMovementNotSentYet) {
  MousePs2 mouse;
  mouse.move(20, 10, 0, 0);
  Host host(mouse, 40000);
  ASSERT_TRUE(host.send(0xFF));
  for (int index = 0; index < 3; ++index) host.receive();
  ASSERT_TRUE(host.send(0xEB));
  host.receive();
  host.receive();
  EXPECT_EQ(host.receive(), 0U);
  EXPECT_EQ(host.receive(), 0U);
}

TEST(MousePs2, AFrameWithAWrongParityIsAcknowledgedButDropped) {
  MousePs2 mouse;
  mouse.move(20, 0, 0, 0);
  Host host(mouse, 40000);
  ASSERT_TRUE(host.send(0xEB, false)) << "鼠标收完一帧总会给应答脉冲";
  EXPECT_TRUE(host.clockStaysHigh(10000)) << "校验不对的命令没有回应";
  ASSERT_TRUE(host.send(0xEB));
  EXPECT_EQ(host.receive(), 0xFAU);
  host.receive();
  host.receive();
  EXPECT_EQ(host.receive(), 20U) << "丢弃的命令没有取走位移";
}

TEST(MousePs2, TheMouseGivesUpWhenTheHostLetsGoOfTheDataLineBeforeTheFirstRisingEdge) {
  MousePs2 mouse;
  Host host(mouse, 40000);
  host.drive(DRIVE_LOW);
  ASSERT_TRUE(host.waitLine(true)) << "主机拉低数据线后鼠标开始给时钟";
  host.drive(READ_CLOCK);
  ASSERT_TRUE(host.waitLine(false));
  EXPECT_TRUE(host.clockStaysHigh(5000)) << "起始位不是 0，鼠标不再给时钟";
  ASSERT_TRUE(host.send(0xF2)) << "之后的命令照常收";
  EXPECT_EQ(host.receive(), 0xFAU);
}

TEST(MousePs2, ANewRequestCancelsTheQueuedReplyAndGivesItsMovementBack) {
  MousePs2 mouse;
  mouse.move(20, 0, 0, 0);
  Host host(mouse, 40000);
  ASSERT_TRUE(host.send(0xEB));
  ASSERT_TRUE(host.waitLine(true)) << "回应开始送出";
  ASSERT_TRUE(host.send(0xEB));
  EXPECT_EQ(host.receive(), 0xFAU);
  host.receive();
  host.receive();
  EXPECT_EQ(host.receive(), 20U) << "第一个回应没送完就被取消，位移还在第二个回应里";
}

TEST(MousePs2, TheMovementIsReleasedOverAboutAFrameSoTwoReadsBothSeeSome) {
  MousePs2 mouse;
  mouse.move(100, 0, 0, 0);
  Host host(mouse, 10000);
  ASSERT_TRUE(host.send(0xEB));
  for (int index = 0; index < 3; ++index) host.receive();
  const unsigned first = host.receive();
  host.waitUntil(30000);
  ASSERT_TRUE(host.send(0xEB));
  for (int index = 0; index < 3; ++index) host.receive();
  const unsigned second = host.receive();
  EXPECT_GT(first, 0U);
  EXPECT_GT(second, 0U);
  EXPECT_LT(first, 100U) << "第一次只放出了一部分";
  EXPECT_EQ(first + second, 100U) << "两次合起来正好是全部位移";
}

TEST(MousePs2, MovementsThatArriveTogetherAreReleasedOverTheFrameLikeOneBigMovement) {
  MousePs2 mouse;
  for (int index = 0; index < 6; ++index) mouse.move(1, 0, 0, 0);
  Host host(mouse, 10000);
  ASSERT_TRUE(host.send(0xEB));
  for (int index = 0; index < 3; ++index) host.receive();
  const unsigned first = host.receive();
  host.waitUntil(30000);
  ASSERT_TRUE(host.send(0xEB));
  for (int index = 0; index < 3; ++index) host.receive();
  const unsigned second = host.receive();
  EXPECT_GT(first, 0U);
  EXPECT_LT(first, 4U) << "同一时刻到达的 6 个计数不能一次全给出去，要和一个 6 的位移一样按时间放出";
  EXPECT_EQ(first + second, 6U) << "两次合起来正好是全部位移";
}

}  /* namespace */
