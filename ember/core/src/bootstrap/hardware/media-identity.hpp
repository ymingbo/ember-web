/*
 * ------------------------------------------------------------------------
 * 名称：media-identity.hpp
 * 说明：整机存档里软驱盘片与磁带的身份：存档时记下每个软驱里有没有盘片、盘片的大小与来源文件，
 *       以及磁带机里的磁带文件、位置与是否在播放；
 *       读档时核对是不是同一张、同一盘，不是就从原来的文件换回来。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：盘片与磁带的内容不在存档里（它们在软驱与磁带机里，随文件走）；
 *       换回来靠挂在软驱与磁带机上的介质还原（见 contracts/hardware/media-restorer.hpp），
 *       没有挂上时盘片不同拒绝读档、磁带保持原样；
 *       程序在存档之后可能又写了盘，所以盘片的身份只看大小与来源，不看内容的校验值；
 *       磁带的数据线滤波与比较器状态不在存档里，读档后按定位处理，位置回到存档时的那一刻。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>

#include "contracts/hardware/floppy-drive.hpp"
#include "contracts/hardware/media-restorer.hpp"
#include "contracts/hardware/state-stream.hpp"
#include "contracts/hardware/tape-deck.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap {

/** 把一个软驱里的盘片身份写进存档：有没有盘片，有的话是大小与来源文件。 */
inline void saveFloppyIdentity(contracts::hardware::StateWriter& out, const contracts::hardware::FloppyDrive& drive) {
  const bool inserted = drive.inserted();
  out.boolean(inserted);
  if (!inserted) return;
  out.u64(drive.image().size());
  out.text(drive.source());
}

/**
 * 核对存档里记下的盘片是不是现在软驱里的这一张；不是时，
 * 软驱挂着介质还原就从存档时的来源文件把那一张盘重新放进去（存档时没有盘就取出）。
 * @param name 软驱的名字，如 “软驱 A”，写进错误说明。
 * @throws shared::CoreError hardware.stateCorrupt：盘片不是存档时的那一张，而且没有办法换回来。
 */
inline void checkFloppyIdentity(contracts::hardware::StateReader& in, contracts::hardware::FloppyDrive& drive, const std::string& name) {
  const bool wasInserted = in.boolean();
  const std::uint64_t size = wasInserted ? in.u64() : 0;
  const std::string source = wasInserted ? in.text() : std::string();
  const bool same = wasInserted == drive.inserted() && (!wasInserted || (drive.image().size() == size && drive.source() == source));
  if (same) return;
  contracts::hardware::MediaRestorer* restorer = drive.restorer();
  if (restorer == nullptr) {
    if (wasInserted != drive.inserted()) {
      throw contracts::hardware::StateReader::corrupt(name + (wasInserted ? "里的盘片被取出了，请放回存档时的那一张盘" : "里多了一张盘，存档时里面没有盘片"));
    }
    throw contracts::hardware::StateReader::corrupt(name + "里的盘片不是存档时的那一张（存档时是 " + source + "），请换回原来的盘片");
  }
  restorer->restoreFloppy(drive, source);
  if (wasInserted && (!drive.inserted() || drive.image().size() != size)) {
    throw contracts::hardware::StateReader::corrupt(name + "里的盘片文件大小与存档时不同（存档时是 " + source + "），文件已经被换过");
  }
}

/** 磁带机在存档里的身份：有没有磁带、文件、位置与是否在播放。 */
struct TapeIdentity {
  /** 存档时磁带机里有一盘文件磁带。 */
  bool present{false};
  std::string path;
  /** 位置（秒）。 */
  double position{0};
  bool playing{false};
  /** 读档时要把位置与播放状态还原；磁带机接的是实时输入，或没有介质还原且磁带不同时不还原。 */
  bool applies{true};
};

/**
 * 把磁带机里的磁带写进存档：文件、位置与是否在播放；实时输入的来源不记。
 * @throws shared::CoreError hardware.stateUnsupported：磁带机正在录音。
 */
inline void saveTapeIdentity(contracts::hardware::StateWriter& out, contracts::hardware::TapeControl& deck) {
  if (deck.mode() == contracts::hardware::TapeMode::Recording) {
    throw shared::CoreError(contracts::hardware::ERROR_STATE_UNSUPPORTED, "磁带机正在录音，录完之后再存档");
  }
  const bool present = deck.loaded() && !deck.liveSource();
  out.boolean(present);
  if (!present) return;
  out.text(deck.name());
  out.f64(deck.positionSeconds());
  out.boolean(deck.mode() == contracts::hardware::TapeMode::Playing);
}

/**
 * 读回存档里的磁带身份，磁带机里的磁带与它不同时经介质还原换回原来的文件（存档时没有磁带就取出）。
 * 磁带机必须已经从主机上解绑；位置与播放状态要等磁带机重新绑定之后再用 applyTapeIdentity 还原。
 * @throws shared::CoreError hardware.stateCorrupt：磁带文件读不出来。
 */
inline TapeIdentity loadTapeIdentity(contracts::hardware::StateReader& in, contracts::hardware::TapeControl& deck) {
  TapeIdentity identity;
  identity.present = in.boolean();
  if (identity.present) {
    identity.path = in.text();
    identity.position = in.f64();
    identity.playing = in.boolean();
  }
  if (deck.liveSource()) {
    identity.applies = false;
    return identity;
  }
  const bool same = identity.present ? deck.loaded() && deck.name() == identity.path : !deck.loaded();
  if (same) return identity;
  contracts::hardware::MediaRestorer* restorer = deck.restorer();
  if (restorer == nullptr) {
    identity.applies = false;
    return identity;
  }
  restorer->restoreTape(deck, identity.present ? identity.path : std::string());
  return identity;
}

/** 磁带机重新绑定之后，把磁带的位置与播放状态还原到存档时的样子。 */
inline void applyTapeIdentity(const TapeIdentity& identity, contracts::hardware::TapeControl& deck) {
  if (!identity.applies || !identity.present || !deck.loaded()) return;
  deck.seek(identity.position);
  if (identity.playing) deck.play();
}

/** 把一个软驱机械部分的状态写进存档：马达是否转动、磁头所在的磁道、盘片更换标志。 */
inline void saveFloppyMechanics(contracts::hardware::StateWriter& out, const contracts::hardware::FloppyDrive& drive) {
  out.boolean(drive.motorRunning());
  out.u32(drive.cylinder());
  out.boolean(drive.diskChanged());
}

/** 读回软驱机械部分的状态；盘片更换标志只能清除，不能置位，存档时已清除的才还原。 */
inline void loadFloppyMechanics(contracts::hardware::StateReader& in, contracts::hardware::FloppyDrive& drive) {
  const bool motor = in.boolean();
  const std::uint32_t cylinder = in.u32();
  const bool changed = in.boolean();
  if (cylinder > 255) throw contracts::hardware::StateReader::corrupt("软驱的磁头位置超出范围");
  drive.setMotor(motor);
  drive.setCylinder(cylinder);
  if (!changed) drive.clearDiskChanged();
}

}  // namespace ember::bootstrap
