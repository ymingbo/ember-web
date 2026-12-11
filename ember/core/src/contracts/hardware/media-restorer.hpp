/*
 * ------------------------------------------------------------------------
 * 名称：media-restorer.hpp
 * 说明：硬件契约：介质还原。读档时盘片或磁带与存档时不同，
 *       主机经它把存档时的那一张盘、那一盘磁带从原来的文件重新放回去。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：软驱与磁带机是独立于主机的设备，读文件的办法在它们之外（介质服务），
 *       由介质服务把自己挂到软驱与磁带机上（setRestorer）；没有挂上时读档只能核对，不能还原；
 *       还原在模拟线程上进行，失败时抛 hardware.stateCorrupt 并写明原因。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <string>

namespace ember::contracts::hardware {

class FloppyDrive;
class TapeControl;

/** 介质还原。 */
class MediaRestorer {
 public:
  virtual ~MediaRestorer() = default;

  /**
   * 把软驱里的盘片换成 source 文件里的那一张；source 为空表示取出盘片。
   * @throws shared::CoreError hardware.stateCorrupt：文件读不出来，或换盘前写回修改失败。
   */
  virtual void restoreFloppy(FloppyDrive& drive, const std::string& source) = 0;

  /**
   * 把磁带机里的磁带换成 path 文件里的那一盘，位置回到开头；path 为空表示取出磁带。
   * @throws shared::CoreError hardware.stateCorrupt：文件读不出来。
   */
  virtual void restoreTape(TapeControl& deck, const std::string& path) = 0;
};

}  // namespace ember::contracts::hardware
