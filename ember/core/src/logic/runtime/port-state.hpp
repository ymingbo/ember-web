/*
 * ------------------------------------------------------------------------
 * 名称：port-state.hpp
 * 说明：存档里的端口记录：把各端口接的设备写在主机状态前面，读档时先读出来，再把主机状态交给主机。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：格式：4 字节标记 "EPRT"，1 字节端口数，每个端口依次是 1 字节端口名长度、端口名、
 *       1 字节设备名长度、设备名，后面是主机自己的状态；没有标记的字节流整个是主机状态；
 *       没有端口配置时不写这一段。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "contracts/hardware/port-devices.hpp"

namespace ember::logic::runtime {

/** 读出来的存档内容：端口配置与主机状态。 */
struct DecodedPortState {
  /** 存档里记着的端口配置；没有记录时为空。 */
  contracts::hardware::PortConfig ports;
  /** 主机自己的状态，指向传入的字节流。 */
  std::span<const std::uint8_t> machine;
};

/**
 * 在主机状态前面写上端口配置。
 * @param ports 端口配置；为空时原样返回主机状态。
 * @param machine 主机自己的状态。
 */
[[nodiscard]] std::vector<std::uint8_t> encodePortState(const contracts::hardware::PortConfig& ports, std::vector<std::uint8_t> machine);

/** 读出端口配置与主机状态；没有端口记录的字节流整个当作主机状态；记录不完整时当作没有记录。 */
[[nodiscard]] DecodedPortState decodePortState(std::span<const std::uint8_t> bytes);

}  /* namespace ember::logic::runtime */
