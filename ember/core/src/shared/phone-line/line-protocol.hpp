/*
 * ------------------------------------------------------------------------
 * 名称：line-protocol.hpp
 * 说明：电话线协议：Ember 与电话局程序之间的 TCP 连接代表一根电话线，这里是消息的编码、解码与分帧。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：每条消息：1 字节类型、2 字节长度（小端，只含内容）、内容；长度不超过 MAX_PAYLOAD，格式不对立即断开；
 *       登记（Ember 到电话局）：版本 1 字节；本线号码由电话局分配；
 *       登记结果（电话局到 Ember）：接受 1 字节（1 接受，0 拒绝）、号码长度 1 字节、号码（ASCII 数字，接受时是分配给本线的号码，拒绝时长度为 0）、原因（UTF-8，可以为空）；
 *       声音（双向）：1 字节重复标志（0 正常，1 欠载重复块）加 16 位小端采样，1 到 639 个（8 kHz，一般 160 个即 20 毫秒）；
 *       重复块是交换机在一方静默时重复上一块维持载波用的，接收方只用它维持载波，解调出的字节丢弃；
 *       钩键（Ember 到电话局）：1 字节（1 摘机，0 挂机）、采样位置 8 字节（小端，从摘机后第一个采样算起）；
 *       振铃（电话局到 Ember）：1 字节（1 开始，0 停止）；
 *       必须先登记，登记结果为接受之后才有别的消息。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ember::shared::phoneline {

/** 协议版本。 */
inline constexpr std::uint8_t PROTOCOL_VERSION = 1;
/** 消息内容的最大长度（字节）。 */
inline constexpr std::size_t MAX_PAYLOAD = 1280;
/** 一条声音消息里最多的采样数（内容首字节是重复标志）。 */
inline constexpr std::size_t MAX_AUDIO_SAMPLES = (MAX_PAYLOAD - 1) / 2;
/** 号码的最大位数。 */
inline constexpr std::size_t MAX_NUMBER_DIGITS = 16;

/** 消息类型。 */
enum class MessageType : std::uint8_t { Register = 1, RegisterResult = 2, Audio = 3, Hook = 4, Ring = 5 };

/** 一条消息。 */
struct Message {
  MessageType type{MessageType::Audio};
  std::vector<std::uint8_t> payload;
};

/** 把一条消息编码成字节。 */
[[nodiscard]] std::vector<std::uint8_t> encode(MessageType type, std::span<const std::uint8_t> payload);

[[nodiscard]] std::vector<std::uint8_t> makeRegister();
[[nodiscard]] std::vector<std::uint8_t> makeRegisterResult(bool accepted, std::string_view number, std::string_view reason);
/** @param repeated 欠载重复块：接收方只维持载波，不解调出字节。 */
[[nodiscard]] std::vector<std::uint8_t> makeAudio(std::span<const std::int16_t> samples, bool repeated = false);
[[nodiscard]] std::vector<std::uint8_t> makeHook(bool offHook, std::uint64_t position);
[[nodiscard]] std::vector<std::uint8_t> makeRing(bool start);

/** 登记消息的内容。 */
struct RegisterInfo {
  std::uint8_t version{0};
};
[[nodiscard]] std::optional<RegisterInfo> parseRegister(std::span<const std::uint8_t> payload);

/** 登记结果的内容。 */
struct RegisterResultInfo {
  bool accepted{false};
  /** 分配给本线的号码；拒绝时为空。 */
  std::string number;
  std::string reason;
};
[[nodiscard]] std::optional<RegisterResultInfo> parseRegisterResult(std::span<const std::uint8_t> payload);

/** 声音消息的内容。 */
struct AudioBlock {
  std::vector<std::int16_t> samples;
  /** 欠载重复块：只维持载波，解调出的字节丢弃。 */
  bool repeated{false};
};
/** 声音消息里的采样与重复标志；内容长度不对时没有值。 */
[[nodiscard]] std::optional<AudioBlock> parseAudio(std::span<const std::uint8_t> payload);

/** 钩键消息的内容。 */
struct HookInfo {
  bool offHook{false};
  std::uint64_t position{0};
};
[[nodiscard]] std::optional<HookInfo> parseHook(std::span<const std::uint8_t> payload);

/** 振铃消息的内容：true 开始，false 停止。 */
[[nodiscard]] std::optional<bool> parseRing(std::span<const std::uint8_t> payload);

/** 号码是否合格：1 到 16 位 ASCII 数字。 */
[[nodiscard]] bool validNumber(std::string_view number);

/** 把收到的字节拼成消息；格式不对时 failed 为真，之后不再产生消息。 */
class FrameReader {
 public:
  /** 送入收到的字节。 */
  void feed(std::span<const std::uint8_t> bytes);
  /** 取下一条完整的消息；没有时返回空。 */
  [[nodiscard]] std::optional<Message> next();
  /** 收到了不合格的消息（类型未知或长度超限）。 */
  [[nodiscard]] bool failed() const { return failed_; }

 private:
  std::deque<std::uint8_t> buffer_;
  bool failed_{false};
};

}  // namespace ember::shared::phoneline
