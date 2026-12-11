/*
 * ------------------------------------------------------------------------
 * 名称：cartridge-hardware.hpp
 * 说明：硬件契约：插件清单声明的学习机硬件：制式、接在输入口 $4016-$4017 上的设备、
 *       接在卡带地址范围内的设备。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-04
 * 备注：这里只有清单解析出的数据；设备的接口在 cartridge-device.hpp，
 *       按类型名创建设备的目录在 hardware-catalog.hpp。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace ember::contracts::hardware {

/**
 * 制式：Ntsc 与 Pal 是任天堂红白机的两种真机标准：Ntsc 主时钟 21.477272 MHz、CPU 12 分频、
 * 每帧 262 行；Pal 主时钟 26.601712 MHz、CPU 16 分频、每帧 312 行、vblank 从第 241 行起，
 * 两者的 APU 周期表不同。Dendy 是国产 50 Hz 机型（含学习机）的时序：主时钟 26.601712 MHz、
 * CPU 15 分频（约 1.7734 MHz），每帧 312 行（可以加到 313 行）、vblank 从第 291 行起，
 * 没有奇数帧跳点，APU 用 NTSC 周期表。
 */
enum class Region : std::uint8_t { Ntsc, Pal, Dendy };

/** 设备的选项值。 */
using OptionValue = std::variant<bool, std::int64_t, std::string>;

/**
 * 卡带地址到设备寄存器的路由：地址按掩码相与后等于 address 时，
 * 读、写分别交给名字为 read、write 的寄存器，
 * 名字为空表示这个方向不处理。
 */
struct RegisterRoute {
  /** 相与之后要等于的地址。 */
  std::uint16_t address{0};
  /** 地址的掩码。 */
  std::uint16_t mask{0xFFFF};
  /** 读交给的寄存器名，空表示不处理读。 */
  std::string read;
  /** 写交给的寄存器名，空表示不处理写。 */
  std::string write;
};

/** 清单声明的一个设备。 */
struct HardwareDevice {
  /** 清单里的标识，脚本用它经 ctx.device 访问设备。 */
  std::string id;
  /** 目录里的类型名。 */
  std::string type;
  /** 设备的选项，选项名与取值由设备类型规定。 */
  std::map<std::string, OptionValue> options;
  /** 键位表：宿主上的物理键位名对应到设备自己的键位名，只写与设备默认键位不同的项。 */
  std::map<std::string, std::string> keymap;
  /** 卡带地址范围内的设备占的地址范围，两端都包含；输入口设备与没有路由的设备不用。 */
  std::uint16_t first{0};
  std::uint16_t last{0};
  /**
   * 卡带地址范围内的设备的寄存器路由；没有路由的设备不占地址，
   * 只经脚本的 ctx.device 访问；输入口设备不用。
   */
  std::vector<RegisterRoute> routes;
};

/** 一张卡带（学习机）声明的全部硬件。 */
struct CartridgeHardware {
  /** 制式。 */
  Region region{Region::Ntsc};
  /** 每帧的行数，0 表示用制式的默认值；只对 Dendy 有意义。 */
  std::uint16_t frameLines{0};
  /** 接在输入口 $4016-$4017 上的设备。 */
  std::vector<HardwareDevice> ports;
  /** 接在卡带地址范围内的设备。 */
  std::vector<HardwareDevice> bus;

  /** 是否什么也没有声明（经典 FC 的默认）。 */
  [[nodiscard]] bool empty() const noexcept { return region == Region::Ntsc && frameLines == 0 && ports.empty() && bus.empty(); }
};

}  /* namespace ember::contracts::hardware */
