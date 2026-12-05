/*
 * ------------------------------------------------------------------------
 * 名称：input-port.hpp
 * 说明：$4016-$4017 输入口：下层是手柄口与 APU 的帧计数器，上层按顺序接一组信号源（键盘、鼠标、
 *       磁带、打印机状态线等）；各机型与卡带声明的设备共用这一份。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：合并规则：
 *       1. 手柄口只接到接线表里的位（padMask），其余位由接线表定成固定值（fixedMask、fixedValue）
 *          或不驱动（开放总线）；
 *       2. 接在单独信号线上的信号源（padSocket() 为空）
 *       与下层按线或合并：读数的每一位是各方驱动值的或；
 *       3. 插在手柄插座上的信号源（鼠标、接在手柄数据线上的打印机状态线）接通时占用插座：
 *          这个口的手柄位读作 0（像没插手柄），
 *          再与信号源驱动的值按线或；没接通时不读它，手柄照常工作；
 *       4. 每次写都交给下层与全部信号源，读数按接上的顺序合并。
 *       写入原样交给下层（手柄的锁存线、APU 的帧计数器）与全部信号源。
 *       哪个插座被占用由设备自己的 padSocket() 自动得出，机型与卡带不另外登记。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/input-port-device.hpp"

namespace ember::bootstrap::hardware {

/**
 * 输入口的两个地址：$4016（手柄口 1，写它是手柄的锁存线）
 * 与 $4017（手柄口 2，写它是 APU 的帧计数器）。
 */
inline constexpr std::uint16_t PORT_4016_ADDRESS = 0x4016;
inline constexpr std::uint16_t PORT_4017_ADDRESS = 0x4017;

/** 输入口的 $4016、$4017 各自的接线：哪些位来自手柄口，哪些位是固定值。 */
struct InputPortWiring {
  /** 来自手柄口的位。 */
  std::uint8_t padMask;
  /** 总是驱动的位（不接任何信号源时的值见 fixedValue）。 */
  std::uint8_t fixedMask;
  /** fixedMask 里各位不接信号源时的值。 */
  std::uint8_t fixedValue;
};

/** $4016、$4017 的标准接线：手柄口驱动低 5 位，其余位是开放总线。 */
inline constexpr std::array<InputPortWiring, 2> STANDARD_INPUT_WIRING{{{0x1F, 0x00, 0x00}, {0x1F, 0x00, 0x00}}};

/** $4016-$4017 输入口。 */
class InputPort final : public contracts::hardware::BusDevice {
 public:
  /**
   * @param padApu 手柄口与 APU 帧计数器的转接设备，读写都先交给它。
   * @param wiring $4016、$4017 各自的接线。
   */
  explicit InputPort(contracts::hardware::BusDevice& padApu,
                     std::array<InputPortWiring, 2> wiring = STANDARD_INPUT_WIRING);

  /**
   * 换掉接在上面的全部信号源，读数按 layers 的顺序合并；信号源的生存期由持有者负责，
   * 要长于它接在输入口上的时间。
   */
  void setLayers(std::vector<contracts::hardware::InputPortDevice*> layers) { layers_ = std::move(layers); }

  /** 现在被接通的设备占用的手柄插座，按接上的顺序。 */
  [[nodiscard]] std::vector<contracts::hardware::PadOccupancy> occupancies() const;

  /** 读 $4016 或 $4017：按文件头的规则合并下层与各信号源的读数。 */
  contracts::hardware::BusRead read(std::uint16_t address) override;

  /** 写 $4016 或 $4017：交给下层与全部信号源。 */
  void write(std::uint16_t address, std::uint8_t value) override;

 private:
  /** 手柄口与 APU 帧计数器的转接设备。 */
  contracts::hardware::BusDevice& padApu_;
  /** $4016、$4017 各自的接线。 */
  std::array<InputPortWiring, 2> wiring_;
  /** 接在上面的信号源，按合并顺序。 */
  std::vector<contracts::hardware::InputPortDevice*> layers_;
};

}  /* namespace ember::bootstrap::hardware */
