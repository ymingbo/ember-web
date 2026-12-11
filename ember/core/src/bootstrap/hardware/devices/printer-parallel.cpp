/*
 * ------------------------------------------------------------------------
 * 名称：printer-parallel.cpp
 * 说明：设备类型 printer-parallel 的实现，见 printer-parallel.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/printer-parallel.hpp"

#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "printer-parallel";

/** 状态寄存器里各状态线的位。 */
constexpr unsigned BIT_BUSY_N = 0;
constexpr unsigned BIT_ACK = 1;
constexpr unsigned BIT_PAPER_OUT = 2;
constexpr unsigned BIT_SELECT = 3;
constexpr unsigned BIT_ERROR = 4;

/** 并口打印机的寄存器入口。 */
class PrinterParallelDevice final : public hw::CartridgeDevice {
 public:
  explicit PrinterParallelDevice(hw::ParallelPort& port) : port_(port) {}

  void reset(bool power) override { static_cast<void>(power); }

  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    static_cast<void>(sideEffects);
    if (name == "status") {
      return static_cast<std::uint8_t>((port_.busyN() ? 1U << BIT_BUSY_N : 0U) | (port_.ack() ? 1U << BIT_ACK : 0U) | (port_.paperOut() ? 1U << BIT_PAPER_OUT : 0U) |
                                       (port_.select() ? 1U << BIT_SELECT : 0U) | (port_.error() ? 1U << BIT_ERROR : 0U));
    }
    unknownRegister(TYPE, name);
  }

  void writeRegister(std::string_view name, std::uint8_t value) override {
    const bool level = (value & 0x01U) != 0;
    if (name == "data") {
      port_.writeData(value);
    } else if (name == "strobeN") {
      port_.setStrobeN(level);
    } else if (name == "selectN") {
      port_.setSelectPrinterN(level);
    } else if (name == "lineFeedN") {
      port_.setLineFeedN(level);
    } else if (name == "reset") {
      port_.setReset(level);
    } else {
      unknownRegister(TYPE, name);
    }
  }

  [[nodiscard]] std::uint32_t state(std::string_view name) const override {
    if (name == "busyN") return port_.busyN() ? 1U : 0U;
    if (name == "ack") return port_.ack() ? 1U : 0U;
    if (name == "paperOut") return port_.paperOut() ? 1U : 0U;
    if (name == "select") return port_.select() ? 1U : 0U;
    if (name == "error") return port_.error() ? 1U : 0U;
    unknownRegister(TYPE, name);
  }

  /* 寄存器入口没有自己的状态，并口与打印机在主机里，进行中的页不存。 */
  void saveState(hw::StateWriter& out) const override { out.section(hw::stateTag("DPRP")); }

  void loadState(hw::StateReader& in) override { in.section(hw::stateTag("DPRP")); }

 private:
  hw::ParallelPort& port_;
};

}  /* namespace */

/** 没有选项，只核对路由里读写的寄存器名。 */
std::string checkPrinterParallel(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {}); !problem.empty()) return problem;
  return checkRouteRegisters(spec, {"status"}, {"data", "strobeN", "selectN", "lineFeedN", "reset"});
}

/** 创建并口打印机的寄存器入口。 */
std::unique_ptr<hw::CartridgeDevice> createPrinterParallel(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment) {
  static_cast<void>(spec);
  return std::make_unique<PrinterParallelDevice>(environment.parallel);
}

}  /* namespace ember::bootstrap::hardware */
