/*
 * ------------------------------------------------------------------------
 * 名称：mouse-yuxing.cpp
 * 说明：设备类型 mouse-yuxing 的实现，见 mouse-yuxing.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-06
 * 备注：鼠标模块的位移要在每帧开始时锁存，这里按调度器的时间算出帧序号，
 *       序号变了就锁存一次；包里是 0 的位不驱动位 0，是 1 的位把位 0 驱动为 1，
 *       鼠标没有接通（界面没有捕获鼠标）时什么也不驱动。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/devices/mouse-yuxing.hpp"

#include <optional>
#include <string_view>

#include "bootstrap/hardware/devices/declaration.hpp"
#include "bootstrap/hardware/input-port.hpp"
#include "bootstrap/hardware/mouse-motion.hpp"
#include "logic/hardware/mouse-yuxing/mouse-yuxing.hpp"

namespace ember::bootstrap::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr std::string_view TYPE = "mouse-yuxing";

/** 位 0：包的数据位。 */
constexpr std::uint8_t DATA_BIT = 0x01;

/** 【Web 移植补丁】事件里带的是不是画面绝对坐标（未捕获 Pointer Lock 的普通鼠标）。 */
bool hasPointer(const hw::MouseInput& input) {
  return input.kind == hw::MouseKind::Move && input.hasPointer;
}

/** 把一步里的按键换成鼠标模块的按键位；这种鼠标没有中键。 */
std::uint8_t mouseButtons(const MouseStep& step) {
  return static_cast<std::uint8_t>((step.left ? logic::hardware::MouseYuxing::BUTTON_LEFT : 0) |
                                   (step.right ? logic::hardware::MouseYuxing::BUTTON_RIGHT : 0));
}

/** 裕兴串行鼠标设备。 */
class MouseYuxingDevice final : public hw::PortDevice {
 public:
  MouseYuxingDevice(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment)
      : scheduler_(environment.scheduler),
        ticksPerFrame_(static_cast<hw::MasterTime>(environment.masterClockHz / environment.framesPerSecond)),
        readAddress_(option<std::int64_t>(spec, "port", 1) == 2 ? PORT_4017_ADDRESS : PORT_4016_ADDRESS) {}

  void reset(bool power) override {
    static_cast<void>(power);
    mouse_.reset();
    motion_.reset();
    frame_ = -1;
  }

  std::uint8_t readRegister(std::string_view name, bool sideEffects) override {
    static_cast<void>(sideEffects);
    unknownRegister(TYPE, name);
  }

  void writeRegister(std::string_view name, std::uint8_t value) override {
    static_cast<void>(value);
    unknownRegister(TYPE, name);
  }

  [[nodiscard]] std::uint32_t state(std::string_view name) const override { unknownRegister(TYPE, name); }

  void write(std::uint16_t address, std::uint8_t value) override {
    if (address != PORT_4016_ADDRESS) return;
    syncFrame();
    mouse_.write(value);
  }

  hw::BusRead read(std::uint16_t address) override {
    if (address != readAddress_) return hw::releaseBus();
    return mouse_.read() != 0 ? hw::driveBus(DATA_BIT, DATA_BIT) : hw::releaseBus();
  }

  bool mouse(const hw::MouseInput& input) override {
    noteConnection(input, connected_);
    mouse_.setPacketMotion(input.packetMotion);
    /* 【Web 移植补丁】未捕获 Pointer Lock 时浏览器只给画面绝对坐标（x、y 有效，
       dx、dy 恒为 0），桌面版靠系统给的位移，两条路在这里分流。
       判据必须是「有没有绝对坐标」（x >= 0），不能看「本步位移是否为 0」：
       MouseMotion::take() 会把小数位移攒够 1 个单位才吐出，吐出的那一步
       dx/dy 基本不为 0，用它当判据等于只剩位移一条路，未捕获时鼠标纹丝不动。
       画面坐标 0 是合法位置，也不能拿 x == 0 判断。 */
    if (hasPointer(input)) {
      const std::uint8_t buttons = static_cast<std::uint8_t>(
          (input.buttons & 0x01U ? logic::hardware::MouseYuxing::BUTTON_LEFT : 0) |
          (input.buttons & 0x02U ? logic::hardware::MouseYuxing::BUTTON_RIGHT : 0));
      mouse_.setPointer(static_cast<int>(input.x), static_cast<int>(input.y), buttons);
      return true;
    }
    const std::optional<MouseStep> step = motion_.take(input);
    if (!step) return false;
    mouse_.move(step->dx, step->dy, mouseButtons(*step));
    return true;
  }

  /** 鼠标插在手柄插座上：界面捕获鼠标期间接通并占用插座，没有捕获时不驱动任何位。 */
  [[nodiscard]] std::optional<hw::PadSocket> padSocket() const override {
    return hw::PadSocket{readAddress_ == PORT_4017_ADDRESS ? 1U : 0U, hw::PadOccupant::Mouse, connected_};
  }

  void saveState(hw::StateWriter& out) const override {
    out.section(hw::stateTag("DMYX"));
    mouse_.saveState(out);
    out.i64(frame_);
  }

  /* 位移的小数余量不存，读档后从零重新累积；接通状态由界面的捕获决定，保持现状。 */
  void loadState(hw::StateReader& in) override {
    in.section(hw::stateTag("DMYX"));
    mouse_.loadState(in);
    frame_ = in.i64();
    motion_.reset();
  }

 private:
  /** 进入新的一帧时锁存位移与按键。 */
  void syncFrame() {
    if (ticksPerFrame_ <= 0) return;
    const hw::MasterTime frame = scheduler_.now() / ticksPerFrame_;
    if (frame == frame_) return;
    frame_ = frame;
    mouse_.syncFrame();
  }

  hw::Scheduler& scheduler_;
  /** 一帧的主时钟节拍数。 */
  hw::MasterTime ticksPerFrame_;
  /** 包从哪个地址读出：$4016 或 $4017。 */
  std::uint16_t readAddress_;
  logic::hardware::MouseYuxing mouse_;
  /** 界面的鼠标事件到整数位移的换算。 */
  MouseMotion motion_;
  /** 上次锁存时的帧序号。 */
  hw::MasterTime frame_{-1};
  /** 界面是否正捕获着鼠标。 */
  bool connected_{false};
};

}  /* namespace */

/** 先核对选项名与类型，再核对 port 的取值。 */
std::string checkMouseYuxing(const hw::HardwareDevice& spec) {
  if (const std::string problem = checkOptionNames(spec, {"port"}); !problem.empty()) return problem;
  if (const std::string problem = checkOptionType<std::int64_t>(spec, "port", "整数"); !problem.empty()) return problem;
  const std::int64_t port = option<std::int64_t>(spec, "port", 1);
  if (port != 1 && port != 2) return "选项 port 只能是 1 或 2";
  return {};
}

/** 创建裕兴串行鼠标设备。 */
std::unique_ptr<hw::PortDevice> createMouseYuxing(const hw::HardwareDevice& spec, const hw::DeviceEnvironment& environment) {
  return std::make_unique<MouseYuxingDevice>(spec, environment);
}

}  /* namespace ember::bootstrap::hardware */
