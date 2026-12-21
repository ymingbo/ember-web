/*
 * ------------------------------------------------------------------------
 * 名称：line-protocol.cpp
 * 说明：电话线协议的实现，见 line-protocol.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * ------------------------------------------------------------------------
 */

#include "shared/phone-line/line-protocol.hpp"

#include <algorithm>

namespace ember::shared::phoneline {

namespace {

constexpr std::size_t HEADER_SIZE = 3;

bool knownType(std::uint8_t value) { return value >= static_cast<std::uint8_t>(MessageType::Register) && value <= static_cast<std::uint8_t>(MessageType::Ring); }

}  // namespace

std::vector<std::uint8_t> encode(MessageType type, std::span<const std::uint8_t> payload) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(HEADER_SIZE + payload.size());
  bytes.push_back(static_cast<std::uint8_t>(type));
  bytes.push_back(static_cast<std::uint8_t>(payload.size() & 0xFFU));
  bytes.push_back(static_cast<std::uint8_t>((payload.size() >> 8) & 0xFFU));
  bytes.insert(bytes.end(), payload.begin(), payload.end());
  return bytes;
}

std::vector<std::uint8_t> makeRegister() {
  const std::uint8_t payload[1] = {PROTOCOL_VERSION};
  return encode(MessageType::Register, payload);
}

std::vector<std::uint8_t> makeRegisterResult(bool accepted, std::string_view number, std::string_view reason) {
  const std::size_t numberLength = std::min<std::size_t>(number.size(), MAX_NUMBER_DIGITS);
  std::vector<std::uint8_t> payload{static_cast<std::uint8_t>(accepted ? 1 : 0), static_cast<std::uint8_t>(numberLength)};
  payload.insert(payload.end(), number.begin(), number.begin() + static_cast<std::ptrdiff_t>(numberLength));
  const std::size_t length = std::min<std::size_t>(reason.size(), MAX_PAYLOAD - payload.size());
  payload.insert(payload.end(), reason.begin(), reason.begin() + static_cast<std::ptrdiff_t>(length));
  return encode(MessageType::RegisterResult, payload);
}

std::vector<std::uint8_t> makeAudio(std::span<const std::int16_t> samples, bool repeated) {
  std::vector<std::uint8_t> payload;
  const std::size_t count = std::min(samples.size(), MAX_AUDIO_SAMPLES);
  payload.reserve(1 + count * 2);
  payload.push_back(repeated ? 1 : 0);
  for (std::size_t index = 0; index < count; ++index) {
    const auto value = static_cast<std::uint16_t>(samples[index]);
    payload.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    payload.push_back(static_cast<std::uint8_t>(value >> 8));
  }
  return encode(MessageType::Audio, payload);
}

std::vector<std::uint8_t> makeHook(bool offHook, std::uint64_t position) {
  std::vector<std::uint8_t> payload{static_cast<std::uint8_t>(offHook ? 1 : 0)};
  for (unsigned shift = 0; shift < 64; shift += 8) payload.push_back(static_cast<std::uint8_t>((position >> shift) & 0xFFU));
  return encode(MessageType::Hook, payload);
}

std::vector<std::uint8_t> makeRing(bool start) {
  const std::uint8_t payload[1] = {static_cast<std::uint8_t>(start ? 1 : 0)};
  return encode(MessageType::Ring, payload);
}

bool validNumber(std::string_view number) {
  return !number.empty() && number.size() <= MAX_NUMBER_DIGITS && std::all_of(number.begin(), number.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::optional<RegisterInfo> parseRegister(std::span<const std::uint8_t> payload) {
  if (payload.size() != 1) return std::nullopt;
  return RegisterInfo{payload[0]};
}

std::optional<RegisterResultInfo> parseRegisterResult(std::span<const std::uint8_t> payload) {
  if (payload.size() < 2) return std::nullopt;
  const std::size_t numberLength = payload[1];
  if (numberLength > MAX_NUMBER_DIGITS || payload.size() < 2 + numberLength) return std::nullopt;
  RegisterResultInfo info;
  info.accepted = payload[0] != 0;
  info.number.assign(payload.begin() + 2, payload.begin() + static_cast<std::ptrdiff_t>(2 + numberLength));
  info.reason.assign(payload.begin() + static_cast<std::ptrdiff_t>(2 + numberLength), payload.end());
  return info;
}

std::optional<AudioBlock> parseAudio(std::span<const std::uint8_t> payload) {
  if (payload.size() < 3 || (payload.size() - 1) % 2 != 0 || payload.size() > MAX_PAYLOAD) return std::nullopt;
  AudioBlock block;
  block.repeated = payload[0] != 0;
  block.samples.resize((payload.size() - 1) / 2);
  for (std::size_t index = 0; index < block.samples.size(); ++index) {
    block.samples[index] = static_cast<std::int16_t>(static_cast<std::uint16_t>(payload[1 + index * 2] | (payload[2 + index * 2] << 8)));
  }
  return block;
}

std::optional<HookInfo> parseHook(std::span<const std::uint8_t> payload) {
  if (payload.size() != 9) return std::nullopt;
  HookInfo info;
  info.offHook = payload[0] != 0;
  for (unsigned index = 0; index < 8; ++index) info.position |= static_cast<std::uint64_t>(payload[1 + index]) << (8 * index);
  return info;
}

std::optional<bool> parseRing(std::span<const std::uint8_t> payload) {
  if (payload.size() != 1) return std::nullopt;
  return payload[0] != 0;
}

void FrameReader::feed(std::span<const std::uint8_t> bytes) {
  if (failed_) return;
  buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
}

std::optional<Message> FrameReader::next() {
  if (failed_ || buffer_.size() < HEADER_SIZE) return std::nullopt;
  const std::uint8_t type = buffer_[0];
  const std::size_t length = static_cast<std::size_t>(buffer_[1]) | (static_cast<std::size_t>(buffer_[2]) << 8);
  if (!knownType(type) || length > MAX_PAYLOAD) {
    failed_ = true;
    buffer_.clear();
    return std::nullopt;
  }
  if (buffer_.size() < HEADER_SIZE + length) return std::nullopt;
  Message message;
  message.type = static_cast<MessageType>(type);
  message.payload.assign(buffer_.begin() + HEADER_SIZE, buffer_.begin() + static_cast<std::ptrdiff_t>(HEADER_SIZE + length));
  buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(HEADER_SIZE + length));
  return message;
}

}  // namespace ember::shared::phoneline
