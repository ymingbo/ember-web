/*
 * ------------------------------------------------------------------------
 * 名称：port-state.cpp
 * 说明：存档里的端口记录的实现，见 port-state.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/runtime/port-state.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace ember::logic::runtime {

namespace {

namespace hw = contracts::hardware;

constexpr std::array<std::uint8_t, 4> kMagic{'E', 'P', 'R', 'T'};

/** 端口名与设备名都很短，一个字节放得下长度；超过的截断。 */
void appendText(std::vector<std::uint8_t>& out, const std::string& text) {
  const std::size_t length = std::min<std::size_t>(text.size(), 255);
  out.push_back(static_cast<std::uint8_t>(length));
  out.insert(out.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(length));
}

/** 从 bytes 的 offset 处读一段带长度的文字，成功时 offset 前进。 */
bool readText(std::span<const std::uint8_t> bytes, std::size_t& offset, std::string& text) {
  if (offset >= bytes.size()) return false;
  const std::size_t length = bytes[offset];
  if (offset + 1 + length > bytes.size()) return false;
  text.assign(reinterpret_cast<const char*>(bytes.data() + offset + 1), length);
  offset += 1 + length;
  return true;
}

}  /* namespace */

std::vector<std::uint8_t> encodePortState(const hw::PortConfig& ports, std::vector<std::uint8_t> machine) {
  if (ports.empty()) return machine;
  std::vector<std::uint8_t> out(kMagic.begin(), kMagic.end());
  out.push_back(static_cast<std::uint8_t>(std::min<std::size_t>(ports.size(), 255)));
  for (std::size_t index = 0; index < ports.size() && index < 255; ++index) {
    appendText(out, ports[index].port);
    appendText(out, ports[index].device);
  }
  out.insert(out.end(), machine.begin(), machine.end());
  return out;
}

DecodedPortState decodePortState(std::span<const std::uint8_t> bytes) {
  DecodedPortState decoded;
  decoded.machine = bytes;
  if (bytes.size() < kMagic.size() + 1 || !std::equal(kMagic.begin(), kMagic.end(), bytes.begin())) return decoded;
  const std::size_t count = bytes[kMagic.size()];
  std::size_t offset = kMagic.size() + 1;
  hw::PortConfig ports;
  for (std::size_t index = 0; index < count; ++index) {
    hw::PortAssignment assignment;
    if (!readText(bytes, offset, assignment.port) || !readText(bytes, offset, assignment.device)) return decoded;
    ports.push_back(std::move(assignment));
  }
  decoded.ports = std::move(ports);
  decoded.machine = bytes.subspan(offset);
  return decoded;
}

}  /* namespace ember::logic::runtime */
