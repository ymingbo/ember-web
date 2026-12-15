#pragma once

#include <deque>
#include <vector>

#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/irq-output.hpp"
#include "contracts/hardware/input-port-device.hpp"
#include "contracts/hardware/scheduler.hpp"

namespace ember::bootstrap {

/** 裕兴拨号软件使用的串行接口。宿主负责 AT 应答和远端会话。 */
class YuxingModemPort final : public contracts::hardware::BusDevice, private contracts::hardware::EventListener {
 public:
  YuxingModemPort(contracts::hardware::BusDevice& input, contracts::hardware::InputPortDevice& mouse,
                  contracts::hardware::Scheduler& scheduler,
                  contracts::hardware::IrqOutput& irq, contracts::hardware::MasterTime cpuTicks)
      : input_(input), mouse_(mouse), scheduler_(scheduler), irq_(irq), cpuTicks_(cpuTicks) {}

  void enable(bool enabled);
  void reset();
  [[nodiscard]] bool enabled() const { return enabled_; }
  bool receive(std::uint8_t value);
  bool receiveCall(const std::uint8_t* data, std::size_t size);
  int takeSent();

  contracts::hardware::BusRead read(std::uint16_t address) override;
  void write(std::uint16_t address, std::uint8_t value) override;

 private:
  void scheduleReceive();
  void onEvent(contracts::hardware::MasterTime, std::uint32_t) override;

  contracts::hardware::BusDevice& input_;
  contracts::hardware::InputPortDevice& mouse_;
  contracts::hardware::Scheduler& scheduler_;
  contracts::hardware::IrqOutput& irq_;
  const contracts::hardware::MasterTime cpuTicks_;
  contracts::hardware::EventId event_{contracts::hardware::NO_EVENT};
  contracts::hardware::MasterTime lastWrite_{0};
  std::deque<std::uint8_t> incoming_;
  std::deque<std::uint8_t> sent_;
  std::deque<std::vector<std::uint8_t>> calls_;
  std::uint8_t previousWrite_{0xff};
  bool mouseClock_{false};
  unsigned noticeByte_{0};
  unsigned noticeRead_{0};
  bool noticeStart_{false};
  std::uint8_t txByte_{0};
  std::uint8_t rxByte_{0};
  unsigned txPosition_{0};
  unsigned rxBit_{8};
  bool enabled_{false};
  bool receiverOn_{false};
};

}  // namespace ember::bootstrap
