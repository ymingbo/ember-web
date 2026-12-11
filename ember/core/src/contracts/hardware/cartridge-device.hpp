/*
 * ------------------------------------------------------------------------
 * 名称：cartridge-device.hpp
 * 说明：硬件契约：插件清单声明的设备的统一接口：按名字读写寄存器、读状态、事件通知、复位，
 *       以及键盘与鼠标的输入；接在输入口上的设备另有 $4016、$4017 的读写。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：设备由主机按声明从设备目录里创建并持有，卡带的寄存器路由与脚本的 ctx.device 只引用它们；
 *       寄存器与状态按名字访问，名字由设备类型规定；名字不认识时抛出 std::out_of_range。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

#include "contracts/hardware/bus-device.hpp"
#include "contracts/hardware/input-event.hpp"
#include "contracts/hardware/input-port-device.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::contracts::hardware {

/** 清单声明的设备的共同接口，脚本经 ctx.device(id) 访问。 */
class CartridgeDevice {
 public:
  virtual ~CartridgeDevice() = default;

  /** 复位；power 为 true 是上电，false 是软复位。 */
  virtual void reset(bool power) = 0;

  /**
   * 按寄存器名读。
   *
   * @param name 寄存器名。
   * @param sideEffects 为 false 时不改变设备状态（调试读与脚本的 peek）。
   * @return 读到的值。
   * @throws std::out_of_range 设备没有这个寄存器。
   */
  virtual std::uint8_t readRegister(std::string_view name, bool sideEffects) = 0;

  /**
   * 按寄存器名写。
   *
   * @param name 寄存器名。
   * @param value 写入的值。
   * @throws std::out_of_range 设备没有这个寄存器。
   */
  virtual void writeRegister(std::string_view name, std::uint8_t value) = 0;

  /**
   * 设备公开的状态（只读，如软驱的盘片是否插入）。
   *
   * @param name 状态名。
   * @return 状态的值。
   * @throws std::out_of_range 设备没有这项状态。
   */
  [[nodiscard]] virtual std::uint32_t state(std::string_view name) const = 0;

  /**
   * 存档：设备自己的全部状态，含它登记在调度器里的事件；
   * 盘片与磁带不在这里（软驱设备只存盘片的身份与驱动器的机械状态），
   * 打印机进行中的页不存，界面捕获鼠标的接通状态与位移的小数余量也不存。
   */
  virtual void saveState(StateWriter& out) const = 0;

  /**
   * 读档：读回 saveState 写出的状态；调度器已经按存档恢复了时钟。
   * 内容超出范围时抛 hardware.stateCorrupt。
   */
  virtual void loadState(StateReader& in) = 0;

  /** 设备产生的声音（单声道，范围 -1 到 1）混进 samples；没有声音的设备不用重写。 */
  virtual void mixAudio(std::vector<float>& samples) { static_cast<void>(samples); }

  /**
   * 设置事件通知：设备发生事件（如软驱控制器请求中断）时调用 listener(事件名)，空函数表示取消；
   * 不产生事件的设备不用重写。事件名由设备类型规定；
   * 通知只在模拟线程上发生，listener 不能保存到设备销毁之后。
   */
  virtual void setEventListener(std::function<void(std::string_view)> listener) { static_cast<void>(listener); }

  /**
   * 按下或松开一个键；不是键盘的设备不用重写。
   *
   * @param code 物理键位，取 KeyboardEvent.code。
   * @param down 是否按下。
   * @return 设备上有这个键位返回 true。
   */
  virtual bool setKey(std::string_view code, bool down) {
    static_cast<void>(code);
    static_cast<void>(down);
    return false;
  }

  /**
   * 鼠标事件；不是鼠标的设备不用重写。
   *
   * @param input 界面送来的鼠标事件。
   * @return 设备收下了这个事件返回 true（主机就不把它交给脚本）。
   */
  virtual bool mouse(const MouseInput& input) {
    static_cast<void>(input);
    return false;
  }

  /** 松开全部按键（上电与复位时由主机调用）；不是键盘的设备不用重写。 */
  virtual void releaseAll() {}
};

/** 接在输入口 $4016-$4017 上的设备：键盘、鼠标、打印机状态线；读写见 InputPortDevice。 */
class PortDevice : public CartridgeDevice, public InputPortDevice {};

}  /* namespace ember::contracts::hardware */
