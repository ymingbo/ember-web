/*
 * ------------------------------------------------------------------------
 * 名称：wav-file.cpp
 * 说明：WAV 文件编码的实现，见 wav-file.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/wav-file.hpp"

#include <algorithm>
#include <cmath>

namespace ember::logic::inspector {

namespace {

void put16(std::vector<std::uint8_t>& out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
  out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  put16(out, static_cast<std::uint16_t>(value & 0xFFFFU));
  put16(out, static_cast<std::uint16_t>(value >> 16));
}

void putTag(std::vector<std::uint8_t>& out, const char* tag) {
  for (int index = 0; index < 4; ++index) out.push_back(static_cast<std::uint8_t>(tag[index]));
}

}  // namespace

std::vector<std::uint8_t> encodeWavMono16(const std::vector<float>& samples, std::uint32_t sampleRate) {
  const auto dataBytes = static_cast<std::uint32_t>(samples.size() * 2);
  std::vector<std::uint8_t> out;
  out.reserve(44 + dataBytes);
  putTag(out, "RIFF");
  put32(out, 36 + dataBytes);
  putTag(out, "WAVE");
  putTag(out, "fmt ");
  put32(out, 16);
  put16(out, 1);
  put16(out, 1);
  put32(out, sampleRate);
  put32(out, sampleRate * 2);
  put16(out, 2);
  put16(out, 16);
  putTag(out, "data");
  put32(out, dataBytes);
  for (const float sample : samples) {
    const float clamped = std::clamp(sample, -1.0F, 1.0F);
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(clamped * 32767.0F))));
  }
  return out;
}

}  // namespace ember::logic::inspector
