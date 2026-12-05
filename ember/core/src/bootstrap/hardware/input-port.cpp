/*
 * ------------------------------------------------------------------------
 * 名称：input-port.cpp
 * 说明：$4016-$4017 输入口的实现，见 input-port.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/input-port.hpp"

#include <optional>

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

/** $4016 与 $4017 只差最低位，用它选接线。 */
constexpr std::uint16_t PORT_SELECT_BIT = 0x0001;

}  /* namespace */

InputPort::InputPort(hw::BusDevice& padApu, std::array<InputPortWiring, 2> wiring)
    : padApu_(padApu), wiring_(wiring) {}

/**
 * 先取手柄口接到的位与固定位，再按顺序叠加各信号源；这个口的插座被接通的设备占用时，
 * 手柄的位读作 0（像没插手柄），只剩设备驱动的值。
 */
hw::BusRead InputPort::read(std::uint16_t address) {
  const unsigned socketIndex = address & PORT_SELECT_BIT;
  const InputPortWiring& wiring = wiring_[socketIndex];
  bool occupied = false;
  for (const hw::InputPortDevice* layer : layers_) {
    const std::optional<hw::PadSocket> socket = layer->padSocket();
    occupied = occupied || (socket.has_value() && socket->connected && socket->pad == socketIndex);
  }
  const hw::BusRead pad = padApu_.read(address);
  const std::uint8_t padValue = occupied ? 0 : static_cast<std::uint8_t>(pad.value & wiring.padMask);
  std::uint8_t value = static_cast<std::uint8_t>(padValue | wiring.fixedValue);
  std::uint8_t driven = static_cast<std::uint8_t>((pad.drivenMask & wiring.padMask) | wiring.fixedMask);
  for (hw::InputPortDevice* layer : layers_) {
    const std::optional<hw::PadSocket> socket = layer->padSocket();
    if (socket.has_value() && !socket->connected) continue;
    const hw::BusRead signal = layer->read(address);
    value = static_cast<std::uint8_t>(value | (signal.value & signal.drivenMask));
    driven = static_cast<std::uint8_t>(driven | signal.drivenMask);
  }
  return hw::BusRead{value, driven};
}

void InputPort::write(std::uint16_t address, std::uint8_t value) {
  padApu_.write(address, value);
  for (hw::InputPortDevice* layer : layers_) layer->write(address, value);
}

/** 接通的手柄插座设备，按叠加顺序列出。 */
std::vector<hw::PadOccupancy> InputPort::occupancies() const {
  std::vector<hw::PadOccupancy> result;
  for (const hw::InputPortDevice* layer : layers_) {
    const std::optional<hw::PadSocket> socket = layer->padSocket();
    if (socket.has_value() && socket->connected) result.push_back(hw::PadOccupancy{socket->pad, socket->occupant});
  }
  return result;
}

}  /* namespace ember::bootstrap::hardware */
