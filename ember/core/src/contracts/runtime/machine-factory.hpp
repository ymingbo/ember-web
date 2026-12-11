/*
 * ------------------------------------------------------------------------
 * 名称：machine-factory.hpp
 * 说明：runtime 契约：按主机型号名创建一台还没有卡带的主机。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：实现在 bootstrap/machines，只有组装根认识具体的主机型号；mapper 清单里的 host 名与这里的型号名一致。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "contracts/hardware/machine.hpp"

namespace ember::contracts::runtime {

/** 整机机型的可选扩展卡配置：哪些卡装上。 */
struct MachineOptions {
  /** 是否装 Z80 协处理卡（只有苹果类机型有这种卡）。 */
  bool z80Card{false};
  /** 是否装汉卡（槽 4，128K 内存卡，只有苹果类机型有这种卡）。 */
  bool ramCard128{false};
};

/** 主机型号目录。 */
class MachineFactory {
 public:
  virtual ~MachineFactory() = default;

  /**
   * 创建主机：已装配好芯片与总线，没有通电，卡槽是空的。
   * @param host 主机型号名，如 fc。
   * @param region 制式：有卡槽的经典 FC 按它装配 CPU、PPU 的分频与每帧的行数。
   * @throws shared::CoreError runtime.hostUnsupported：程序里没有这个型号。
   */
  [[nodiscard]] virtual std::unique_ptr<hardware::Machine> create(const std::string& host, hardware::Region region) const = 0;

  /**
   * 创建整机机型的主机：ROM 在主板上，没有卡带，没有通电。
   * @param machine 机型标识，如 sb2000。
   * @param rom ROM ROM 的内容（不含文件头）。
   * @throws shared::CoreError runtime.hostUnsupported：程序里没有这个机型；hardware.invalidArgument：ROM 的大小不对。
   */
  [[nodiscard]] virtual std::unique_ptr<hardware::Machine> createWithRom(const std::string& machine, std::vector<std::uint8_t> rom, const MachineOptions& options = {}) const = 0;
};

}  // namespace ember::contracts::runtime
