/*
 * ------------------------------------------------------------------------
 * 名称：state-stream.hpp
 * 说明：硬件契约：状态流。存档与读档时，各硬件部件把内部状态写成字节流、再从字节流读回。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：整数一律小端；每个部件以一个四字符的段标记开头（stateTag），读档时核对，
 *       字节流与部件对不上（版本不同、顺序错位）时立即报错，不静默读出错位的数据；
 *       读越界、段标记不符、读完后还有多余字节都抛 hardware.stateCorrupt。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::contracts::hardware {

/** 把四个字符的名字换成段标记（第一个字符在低字节）。 */
constexpr std::uint32_t stateTag(const char (&name)[5]) {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(name[0])) | (static_cast<std::uint32_t>(static_cast<unsigned char>(name[1])) << 8U) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(name[2])) << 16U) | (static_cast<std::uint32_t>(static_cast<unsigned char>(name[3])) << 24U);
}

/** 状态流的写入端。 */
class StateWriter {
 public:
  /** 写一个段标记。 */
  void section(std::uint32_t tag) { u32(tag); }

  void u8(std::uint8_t value) { bytes_.push_back(value); }
  void u16(std::uint16_t value) {
    u8(static_cast<std::uint8_t>(value & 0xFFU));
    u8(static_cast<std::uint8_t>(value >> 8U));
  }
  void u32(std::uint32_t value) {
    u16(static_cast<std::uint16_t>(value & 0xFFFFU));
    u16(static_cast<std::uint16_t>(value >> 16U));
  }
  void u64(std::uint64_t value) {
    u32(static_cast<std::uint32_t>(value & 0xFFFFFFFFU));
    u32(static_cast<std::uint32_t>(value >> 32U));
  }
  void i32(std::int32_t value) { u32(static_cast<std::uint32_t>(value)); }
  void i64(std::int64_t value) { u64(static_cast<std::uint64_t>(value)); }
  void boolean(bool value) { u8(value ? 1 : 0); }
  void f64(double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    u64(bits);
  }

  /** 写定长的字节（读的一方要知道长度）。 */
  void bytes(std::span<const std::uint8_t> data) { bytes_.insert(bytes_.end(), data.begin(), data.end()); }

  /** 写带长度前缀的字节块。 */
  void block(std::span<const std::uint8_t> data) {
    u32(static_cast<std::uint32_t>(data.size()));
    bytes(data);
  }

  /** 写一个字符串（带长度前缀）。 */
  void text(const std::string& value) { block({reinterpret_cast<const std::uint8_t*>(value.data()), value.size()}); }

  [[nodiscard]] const std::vector<std::uint8_t>& data() const { return bytes_; }
  /** 取走写好的字节。 */
  [[nodiscard]] std::vector<std::uint8_t> take() { return std::move(bytes_); }

 private:
  std::vector<std::uint8_t> bytes_;
};

/** 状态流的读取端。 */
class StateReader {
 public:
  explicit StateReader(std::span<const std::uint8_t> data) : data_(data) {}

  /** 读一个段标记并核对，不符抛 hardware.stateCorrupt。 */
  void section(std::uint32_t tag) {
    if (u32() != tag) throw corrupt("状态的段标记不符，存档与当前程序的部件对不上");
  }

  std::uint8_t u8() { return take(1)[0]; }
  std::uint16_t u16() {
    const std::uint16_t low = u8();
    return static_cast<std::uint16_t>(low | (static_cast<std::uint16_t>(u8()) << 8U));
  }
  std::uint32_t u32() {
    const std::uint32_t low = u16();
    return low | (static_cast<std::uint32_t>(u16()) << 16U);
  }
  std::uint64_t u64() {
    const std::uint64_t low = u32();
    return low | (static_cast<std::uint64_t>(u32()) << 32U);
  }
  std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
  std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
  bool boolean() { return u8() != 0; }
  double f64() {
    const std::uint64_t bits = u64();
    double value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  }

  /** 读定长的字节到 out。 */
  void bytes(std::span<std::uint8_t> out) {
    const auto source = take(out.size());
    std::copy(source.begin(), source.end(), out.begin());
  }

  /** 读带长度前缀的字节块。 */
  std::vector<std::uint8_t> block() {
    const std::uint32_t size = u32();
    const auto source = take(size);
    return {source.begin(), source.end()};
  }

  /** 读一个字符串。 */
  std::string text() {
    const auto raw = block();
    return {raw.begin(), raw.end()};
  }

  /**
   * 读带长度前缀的字节块填进 target；
   * 长度必须与 target 现在的大小相同，不同说明存档与现在的机器对不上。
   */
  void fillBlock(std::vector<std::uint8_t>& target) {
    const std::uint32_t size = u32();
    if (size != target.size()) throw corrupt("存储区的大小与存档不同，存档与现在的机器对不上");
    bytes(target);
  }

  /** 读一个不超过 limit 的计数，超过说明数据损坏。 */
  std::uint32_t count(std::uint32_t limit) {
    const std::uint32_t value = u32();
    if (value > limit) throw corrupt("状态里的数量超出合理范围");
    return value;
  }

  [[nodiscard]] std::size_t remaining() const { return data_.size() - position_; }

  /** 读完后核对没有多余的字节。 */
  void finish() const {
    if (remaining() != 0) throw corrupt("状态读完后还有多余的字节");
  }

  [[nodiscard]] static shared::CoreError corrupt(const std::string& message) { return shared::CoreError(ERROR_STATE_CORRUPT, message); }

 private:
  std::span<const std::uint8_t> take(std::size_t size) {
    if (size > remaining()) throw corrupt("状态的字节不够，存档不完整");
    const auto part = data_.subspan(position_, size);
    position_ += size;
    return part;
  }

  std::span<const std::uint8_t> data_;
  std::size_t position_{0};
};

}  // namespace ember::contracts::hardware
