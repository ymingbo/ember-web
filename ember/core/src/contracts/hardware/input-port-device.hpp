/*
 * ------------------------------------------------------------------------
 * 名称：input-port-device.hpp
 * 说明：硬件契约：接在输入口 $4016-$4017 上的信号源（键盘、鼠标、磁带、打印机状态线等）的接口，
 *       以及插在手柄插座上的设备对插座的占用。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：输入口把每次读写交给接在上面的全部信号源，
 *       读数按 bootstrap/hardware/input-port.hpp 的规则合并；
 *       信号源只回答它驱动的位，其余位交给手柄口与其他信号源；
 *       插在手柄插座上的设备接通时占用这个插座（读数取代手柄），没接通时什么也不驱动。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>

#include "contracts/hardware/bus-device.hpp"

namespace ember::contracts::hardware {

/** 占用手柄插座的设备种类。 */
enum class PadOccupant : std::uint8_t { Printer, Mouse, Modem };

/** 一个被设备占用的手柄插座。 */
struct PadOccupancy {
  /** 插座编号：0 是手柄 1（$4016），1 是手柄 2（$4017）。 */
  unsigned pad{0};
  /** 占用它的设备。 */
  PadOccupant occupant{PadOccupant::Printer};

  friend bool operator==(const PadOccupancy&, const PadOccupancy&) = default;
};

/** 插在手柄插座上的设备：插在哪个插座、是什么设备、现在是否接通。 */
struct PadSocket {
  /** 插座编号：0 是手柄 1，1 是手柄 2。 */
  unsigned pad{0};
  /** 设备种类。 */
  PadOccupant occupant{PadOccupant::Printer};
  /** 现在是否接通：接通时占用插座，没接通时不驱动任何位。 */
  bool connected{false};
};

/** 接在输入口 $4016-$4017 上的信号源。 */
class InputPortDevice {
 public:
  virtual ~InputPortDevice() = default;

  /**
   * 程序写 $4016 或 $4017。
   *
   * @param address $4016 或 $4017。
   * @param value 写入的值。
   */
  virtual void write(std::uint16_t address, std::uint8_t value) = 0;

  /**
   * 程序读 $4016 或 $4017。
   *
   * @param address $4016 或 $4017。
   * @return 信号源驱动的位（drivenMask）与它们的值；不驱动任何位时返回 releaseBus()。
   */
  [[nodiscard]] virtual BusRead read(std::uint16_t address) = 0;

  /**
   * 插在手柄插座上的设备给出插座与接通状态；
   * 接在单独信号线上的设备（默认）返回空，读数与手柄按线或合并。
   */
  [[nodiscard]] virtual std::optional<PadSocket> padSocket() const { return std::nullopt; }
};

}  /* namespace ember::contracts::hardware */
