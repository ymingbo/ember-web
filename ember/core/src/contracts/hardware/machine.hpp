/*
 * ------------------------------------------------------------------------
 * 名称：machine.hpp
 * 说明：硬件契约：一台装配好的主机。电源、复位、运行。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：主机由 bootstrap/machines 按主机型号装配；状态快照在调试服务阶段补充。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "contracts/hardware/button-input.hpp"
#include "contracts/hardware/cartridge-hardware.hpp"
#include "contracts/hardware/cartridge-slot.hpp"
#include "contracts/hardware/clock.hpp"
#include "contracts/hardware/input-event.hpp"
#include "contracts/hardware/input-port-device.hpp"
#include "contracts/hardware/cpu.hpp"
#include "contracts/hardware/floppy-drive.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "contracts/hardware/irq-output.hpp"
#include "contracts/hardware/machine-debugger.hpp"
#include "contracts/hardware/ppu.hpp"
#include "contracts/hardware/printer-output.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "contracts/hardware/cartridge-host.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::contracts::hardware {

/** 主机；手柄口的集合（CartridgeHost）由主机提供，供卡带的脚本设置按键。 */
class Machine : public CartridgeHost {
 public:
  virtual ~Machine() = default;

  /** 上电：创建或重置全部芯片与设备到上电状态，随后可以运行。 */
  virtual void powerOn() = 0;

  /** 断电：停止运行，芯片状态丢弃；卡带与介质保持不变。 */
  virtual void powerOff() = 0;

  /** 软复位：只发复位信号，各芯片按自己的复位行为处理。断电时调用无效果。 */
  virtual void softReset() = 0;

  /** 是否已上电。 */
  [[nodiscard]] virtual bool isPoweredOn() const = 0;

  /**
   * 运行指定的主时钟周期数。CPU 的指令不会被中途打断，所以实际经过的时间可能略多。
   * 断电时调用无效果。
   * @param ticks 要运行的主时钟周期数。
   */
  virtual void run(MasterTime ticks) = 0;

  /** 运行到 PPU 完成下一帧画面，CPU 的指令不会被中途打断。断电时调用无效果。 */
  virtual void runFrame() = 0;

  /** 最近一次完成的画面；没有完成过画面时宽高为 0。 */
  [[nodiscard]] virtual FrameBuffer frame() const = 0;

  /**
   * 画面的帧率（每秒帧数），由主时钟与每帧的时间算出；
   * 运行服务按它限速，使声音的产出与播放速度一致。
   */
  [[nodiscard]] virtual double framesPerSecond() const = 0;

  /** 机型写死的制式（学习机、苹果机型，运行中可变的机型返回现在的制式）；制式可由用户选的经典 FC 没有值。 */
  [[nodiscard]] virtual std::optional<Region> fixedRegion() const { return std::nullopt; }

  /** 声音的采样率（赫兹），单声道。 */
  [[nodiscard]] virtual unsigned audioSampleRate() const = 0;

  /**
   * 取走自上次以来生成的声音采样（单声道，范围 -1 到 1）；先清空 samples 再放入。
   * 采样追赶到主机当前的时间；断电时没有新采样。没有人取走时主机只保留最近一小段。
   */
  virtual void takeAudio(std::vector<float>& samples) = 0;

  /**
   * 用户输入：键盘与鼠标的原始事件，由主机型号自己（或经典 FC 的卡带脚本）
   * 处理；游戏手柄的事件不会交给它，手柄口只经 setButtons 设置。
   * @param event 输入事件。
   */
  virtual void input(const InputEvent& event) = 0;

  /**
   * 键盘现在是否属于机器：true 时键盘按键全部交给 input，不能当手柄用；
   * false 时没有被机器占用的键盘按键可以按手柄绑定变成手柄口的按键。
   * 经典 FC 没有键盘，总是 false；学习机在 DOS 里为 true，进入 FC 兼容模式后为 false。
   */
  [[nodiscard]] virtual bool keyboardIsMachineInput() const { return false; }

  /**
   * 主机自己现在是否带鼠标：学习机在 6576 模式下有串口鼠标，进入 FC 兼容模式后没有；
   * 经典 FC 没有（卡带的 mapper 可以另外声明鼠标，由运行服务合并判断）。
   */
  [[nodiscard]] virtual bool hasMouse() const { return false; }

  /** CPU 当前的寄存器，供测试与调试读取；只在指令之间读取有意义。 */
  [[nodiscard]] virtual CpuRegisters cpuRegisters() const = 0;

  /** 主时钟。 */
  [[nodiscard]] virtual const Clock& clock() const = 0;

  /** 卡槽。 */
  virtual CartridgeSlot& cartridgeSlot() = 0;

  /** 卡槽的 IRQ 引脚：卡带经它向 CPU 发出中断；创建卡带时接入。 */
  virtual IrqOutput& cartridgeIrq() = 0;

  /** 调试接口；主机型号不支持调试时为空指针。只在模拟线程使用。 */
  virtual MachineDebugger* debugger() { return nullptr; }

  /** 软驱驱动器的个数；没有软驱的主机型号为 0。 */
  [[nodiscard]] virtual unsigned floppyDriveCount() const { return 0; }

  /**
   * 取软驱驱动器；编号超出 floppyDriveCount() 时返回空指针。
   * 盘片与电源无关：断电时盘片保持不变。只在模拟线程使用。
   */
  virtual FloppyDrive* floppyDrive(unsigned index) {
    static_cast<void>(index);
    return nullptr;
  }

  /** 并口打印机的控制；主机型号没有打印机时为空指针。只在模拟线程使用。 */
  virtual PrinterControl* printer() { return nullptr; }

  /**
   * 现在被设备占用的手柄插座（这些口的手柄不起作用，界面据此在画面上提示）；
   * 用共用输入口的主机型号交给输入口回答。只在模拟线程使用。
   */
  [[nodiscard]] virtual std::vector<PadOccupancy> padOccupancies() const { return {}; }

  /**
   * 换一个端口接的设备（端口与设备的名字见 port-devices.hpp），立即生效，不重新开机；
   * 主机型号没有这个端口或不认识这个设备时没有效果。只在模拟线程使用。
   */
  virtual void setPortDevice(std::string_view port, std::string_view device) {
    static_cast<void>(port);
    static_cast<void>(device);
  }

  /**
   * 主机上的磁带接口所接的磁带机；主机型号没有磁带接口时为空指针。磁带机是独立于主机的设备，
   * 主机只在通电时接上它：断电、换卡带都会让它停止，磁带留在里面。只在模拟线程使用。
   */
  virtual TapeControl* tape() { return nullptr; }

  /**
   * 接上或拔下 Family BASIC 键盘（经典 FC 扩展口上的外设）；
   * 接上后键盘按键按它的键位送给机器，keyboardIsMachineInput 为 true。
   * 主机型号没有扩展口时没有效果。只在模拟线程使用。
   */
  virtual void connectFamilyKeyboard(bool connected) { static_cast<void>(connected); }

  /** 机器上是否有彩色/单色拨动开关（中华学习机 CEC-I 有）。 */
  [[nodiscard]] virtual bool hasColorSwitch() const { return false; }

  /**
   * 把彩色/单色开关拨到彩色（true）或单色（false）；没有这个开关的机型没有效果。只在模拟线程使用。
   */
  virtual void setColorSwitch(bool on) { static_cast<void>(on); }

  /**
   * 应用卡带（学习机）的 mapper 插件声明的硬件：制式、输入口设备与卡带地址范围内的设备；
   * 必须在上电之前、创建卡带之前调用，只有带卡槽的主机型号支持。
   * @throws shared::CoreError hardware.deviceUnknown：设备类型不在目录里；
   *         hardware.floppyUnavailable：设备要软驱，主机没有。
   */
  virtual void applyCartridgeHardware(const CartridgeHardware& hardware) { static_cast<void>(hardware); }

  /**
   * 这个主机型号是否支持存档与读档（该主机上插着的卡带也支持时才算，
   * 卡带不支持时 saveState 仍会抛出）；默认不支持。
   */
  [[nodiscard]] virtual bool supportsState() const { return false; }

  /**
   * 松开键盘上全部按着的键（含 Shift、Ctrl、Alt 这类修饰键）：读档后由运行服务调用，
   * 存档里记着的是存档那一刻按着的键，和现在用户真正按着的不一定一致（不松开就会一直卡住 Ctrl 之类）。
   * 默认什么都不做。只在模拟线程使用。
   */
  virtual void releaseKeys() {}

  /**
   * 存档：把主机与插着的卡带的全部可变状态写成一个字节块（时钟、调度器事件、CPU、PPU、APU、各片 RAM、卡带）。
   * 磁带机、软驱这类独立于主机的设备不在存档里。只在模拟线程使用。
   * @throws shared::CoreError hardware.stateUnsupported：主机型号或卡带不支持（默认），或主机没有通电。
   */
  [[nodiscard]] virtual std::vector<std::uint8_t> saveState() const { throw shared::CoreError(ERROR_STATE_UNSUPPORTED, "这个主机型号不支持存档"); }

  /**
   * 读档：把 saveState 写出的状态恢复到这台主机，主机与卡带必须与存档时是同一种；
   * 状态不完整或对不上时抛 hardware.stateCorrupt，抛出时主机的状态不再可信，调用方要重新上电或读另一个存档。
   * 读档后磁带机重新接上主机并停止。
   * @throws shared::CoreError hardware.stateUnsupported、hardware.stateCorrupt。
   */
  virtual void loadState(std::span<const std::uint8_t> state) {
    static_cast<void>(state);
    throw shared::CoreError(ERROR_STATE_UNSUPPORTED, "这个主机型号不支持读档");
  }
};

}  /* namespace ember::contracts::hardware */
