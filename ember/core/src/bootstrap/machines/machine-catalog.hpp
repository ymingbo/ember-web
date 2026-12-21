/*
 * ------------------------------------------------------------------------
 * 名称：machine-catalog.hpp
 * 说明：主机型号目录：按型号名创建主机；有 fc（经典 FC，要卡带）、
 *       sb97（小霸王 97 学习机，要 ROM）、sb2000（小霸王 2000 学习机，要 ROM）、
 *       bbg1（步步高软驱一号，要 ROM）、bbg98（步步高 98，要 ROM）、
 *       pec9588（金字塔 PEC-9588，要 ROM）、pec586（金字塔 PEC-586(686)，要 ROM）、
 *       yuxingc、yuxingd、yuxing98、yuxingf（裕兴学习机的 C 型、D 型、98 型、F 型，同一个主机类，要 ROM）、
 *       bung（邦谷学习机，要 ROM）、cec1、cece、cec2000（中华学习机 CEC-I、CEC-E、CEC-2000，同一个主机类，
 *       要 ROM）、apple2（苹果 II 原版，要 ROM）、apple2plus（苹果 II+，要 ROM）、apple2e（苹果 IIe，要 ROM）
 *       与 apple2ee（苹果 IIe 增强版，要 ROM）。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：增加主机型号时在这里登记，
 *       同时在 mappers 模块的主机型号目录里登记（bootstrap/modules/mappers.cpp）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>

#include "contracts/hardware/floppy-activity.hpp"
#include "contracts/hardware/pclink-host.hpp"
#include "contracts/hardware/phone-line.hpp"
#include "contracts/hardware/printer-output.hpp"
#include "contracts/runtime/machine-factory.hpp"
#include "logic/hardware/apu-2a03/apu-2a03.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/tape-deck/tape-deck.hpp"
#include "contracts/hardware/hardware-catalog.hpp"

namespace ember::bootstrap {

/** 程序里已有的主机型号。 */
class MachineCatalog final : public contracts::runtime::MachineFactory {
 public:
  /** 全部主机型号输出声音的采样率（赫兹）；声音输出按它打开设备。 */
  static constexpr unsigned AUDIO_SAMPLE_RATE = logic::hardware::Apu2a03::SAMPLE_RATE;

  /**
   * @param devices 设备目录：带卡槽的主机按卡带声明的硬件创建设备；不能为空。
   * @param printerOutput 整机机型的打印机把输出的页交给它；为空时主机不接打印机。
   * @param floppyActivity 软驱的活动通知；可以为空。
   * @param phoneLine 调制解调器接的电话线；为空时主机没有电话线。
   */
  explicit MachineCatalog(std::shared_ptr<const contracts::hardware::HardwareCatalog> devices,
                          std::shared_ptr<contracts::hardware::PrinterOutput> printerOutput = nullptr,
                          std::shared_ptr<contracts::hardware::FloppyActivity> floppyActivity = nullptr,
                          std::shared_ptr<contracts::hardware::PhoneLine> phoneLine = nullptr,
                          std::shared_ptr<contracts::hardware::PcLinkHost> pcLinkHost = nullptr)
      : printerOutput_(std::move(printerOutput)), floppyActivity_(std::move(floppyActivity)), phoneLine_(std::move(phoneLine)), pcLinkHost_(std::move(pcLinkHost)),
        devices_(std::move(devices)) {}

  /**
   * 磁带机：独立于主机的设备，目录里所有有磁带接口的主机都接到这一台；
   * 介质服务用同一台载入与播放磁带。
   */
  [[nodiscard]] std::shared_ptr<contracts::hardware::TapeControl> tapeControl() const { return tapeDeck_; }

  /** 同一台磁带机的实时接入接口：devices 模块用它把磁带接口接到电脑的声音输入与声音输出。 */
  [[nodiscard]] std::shared_ptr<contracts::hardware::TapeLiveControl> tapeLive() const { return tapeDeck_; }

  /**
   * 软驱（0 是软驱 A，1 是软驱 B）：独立于主机的设备，盘片随时可以插入与取出（没有主机、
   * 没有通电也行）；学习机创建时接入它们，盘片留在里面；软驱 B 只有接了第二个软驱的机型才接入。
   */
  [[nodiscard]] contracts::hardware::FloppyDrives floppyDrives() const { return {{floppyDrive_, floppyDriveB_}}; }

  [[nodiscard]] std::unique_ptr<contracts::hardware::Machine> create(const std::string& host, contracts::hardware::Region region) const override;
  [[nodiscard]] std::unique_ptr<contracts::hardware::Machine> createWithRom(const std::string& machine, std::vector<std::uint8_t> rom,
                                                                          const contracts::runtime::MachineOptions& options = {}) const override;

 private:
  /** 按机型装配主机，不应用端口配置。 */
  [[nodiscard]] std::unique_ptr<contracts::hardware::Machine> assemble(const std::string& machine, std::vector<std::uint8_t> rom, const contracts::runtime::MachineOptions& options) const;

  std::shared_ptr<contracts::hardware::PrinterOutput> printerOutput_;
  std::shared_ptr<contracts::hardware::FloppyActivity> floppyActivity_;
  std::shared_ptr<contracts::hardware::PhoneLine> phoneLine_;
  /** PC 通讯电缆的共享目录能力；步步高机型用，为空时电缆不应答。 */
  std::shared_ptr<contracts::hardware::PcLinkHost> pcLinkHost_;
  std::shared_ptr<logic::hardware::TapeDeck> tapeDeck_ = std::make_shared<logic::hardware::TapeDeck>();
  std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDrive_ = std::make_shared<logic::hardware::StandardFloppyDrive>();
  std::shared_ptr<logic::hardware::StandardFloppyDrive> floppyDriveB_ = std::make_shared<logic::hardware::StandardFloppyDrive>();
  /** 设备目录：带卡槽的主机按卡带声明的硬件创建输入口设备与卡带地址范围内的设备。 */
  std::shared_ptr<const contracts::hardware::HardwareCatalog> devices_;
};

}  /* namespace ember::bootstrap */
