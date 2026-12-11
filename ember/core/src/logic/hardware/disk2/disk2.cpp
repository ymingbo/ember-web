/*
 * ------------------------------------------------------------------------
 * 名称：disk2.cpp
 * 说明：5.25 英寸软驱控制器模块的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "logic/hardware/disk2/disk2.hpp"

#include <algorithm>
#include <cmath>
#include <span>

#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::hardware {

namespace hw = contracts::hardware;

namespace {

constexpr unsigned REGISTER_MOTOR_OFF = 8;
constexpr unsigned REGISTER_MOTOR_ON = 9;
constexpr unsigned REGISTER_DRIVE_1 = 10;
constexpr unsigned REGISTER_DRIVE_2 = 11;
constexpr unsigned REGISTER_Q6_LOW = 12;
constexpr unsigned REGISTER_Q6_HIGH = 13;
constexpr unsigned REGISTER_Q7_LOW = 14;
constexpr unsigned REGISTER_Q7_HIGH = 15;
/** 没有盘片时读头读到的杂波，一圈的位数。 */
constexpr std::size_t NOISE_TRACK_BITS = 50000;

}  // namespace

Disk2::Disk2(hw::Scheduler& scheduler, double ticksPerBit, hw::MasterTime motorOffDelay, disk2::FormatChooser chooser)
    : scheduler_(scheduler), ticksPerBit_(ticksPerBit), motorOffDelay_(motorOffDelay), chooser_(chooser) {}

void Disk2::attachDrive(hw::FloppyDrive* drive, unsigned index) {
  if (index >= UNIT_COUNT) return;
  Unit& target = units_[index];
  target.drive = drive;
  target.imageData = nullptr;
  target.imageSize = 0;
  target.imageInserted = false;
  target.format.reset();
  dropCaches(target);
}

void Disk2::reset(bool power) {
  if (motorEvent_ != hw::NO_EVENT) scheduler_.cancel(motorEvent_);
  motorEvent_ = hw::NO_EVENT;
  magnets_ = 0;
  motorOn_ = false;
  selected_ = 0;
  q6_ = false;
  q7_ = false;
  latch_ = 0;
  readLatch_ = 0;
  for (Unit& target : units_) target.cursor = 0;
  dropAllCaches();
  if (power) {
    for (Unit& target : units_) target.halfTrack = 0;
  }
  updateMotor();
  for (Unit& target : units_) {
    if (target.drive != nullptr) target.drive->setCylinder(target.halfTrack / 2);
  }
}

std::optional<std::uint8_t> Disk2::read(unsigned registerNumber) { return access(registerNumber & 0x0FU, false, 0); }

void Disk2::write(unsigned registerNumber, std::uint8_t value) { access(registerNumber & 0x0FU, true, value); }

std::optional<std::uint8_t> Disk2::access(unsigned registerNumber, bool isWrite, std::uint8_t value) {
  refreshMedia();
  if (bitModel()) advance();
  switch (registerNumber) {
    case REGISTER_MOTOR_OFF:
      // 停转要晚一段时间：这段时间里再开马达，盘片还在转。
      if (motorOn_ && motorEvent_ == hw::NO_EVENT) motorEvent_ = scheduler_.scheduleAt(scheduler_.now() + motorOffDelay_, *this, 0);
      break;
    case REGISTER_MOTOR_ON:
      if (motorEvent_ != hw::NO_EVENT) scheduler_.cancel(motorEvent_);
      motorEvent_ = hw::NO_EVENT;
      motorOn_ = true;
      updateMotor();
      break;
    case REGISTER_DRIVE_1:
    case REGISTER_DRIVE_2:
      selected_ = registerNumber == REGISTER_DRIVE_1 ? 0 : 1;
      // 新选中的驱动器盘片从此刻起转：位置不能还停在上次选中时。
      unit().cursor = static_cast<std::int64_t>(static_cast<double>(scheduler_.now()) / ticksPerBit_);
      updateMotor();
      break;
    case REGISTER_Q6_LOW:
      // 读模式切回移位态；位级模型的写移位与 Q6 无关。半字节模型的数据寄存器读写都发生在这个地址上。
      q6_ = false;
      if (!bitModel()) nibbleDataAccess();
      break;
    case REGISTER_Q6_HIGH:
      q6_ = true;
      if (q7_ && isWrite) {
        // 装入态写：数据同时进锁存器与移位寄存器（位级模型靠移位器逐位移出，半字节模型取锁存器）。
        latch_ = value;
        shiftReg_ = value;
      } else if (spinning()) {
        // 检测写保护：锁存器饱和为全 1（写保护）或全 0，并清零移位寄存器与锁存保持；
        // 盘片没转时锁存器保持现状不动。
        readLatch_ = unit().drive->inserted() && writeProtected() ? 0xFFU : 0x00U;
        readShift_ = 0;
        latchDelay_ = 0;
      }
      break;
    case REGISTER_Q7_LOW:
      if (q7_) finishWrite();
      q7_ = false;
      break;
    case REGISTER_Q7_HIGH:
      if (!q7_) {
        q7_ = true;
        unit().sessionDirty = false;
      }
      if (q6_ && isWrite) {
        latch_ = value;
        shiftReg_ = value;
      }
      break;
    default:
      setPhase(registerNumber >> 1, (registerNumber & 1U) != 0);
      break;
  }
  if ((registerNumber & 1U) != 0) return std::nullopt;
  // 偶数编号一律返回数据锁存器：检写保护时它已饱和为全 1 或全 0。
  if (q7_) return latch_;
  return readData();
}

void Disk2::setPhase(unsigned phase, bool on) {
  const auto bit = static_cast<std::uint8_t>(1U << phase);
  magnets_ = static_cast<std::uint8_t>(on ? (magnets_ | bit) : (magnets_ & ~bit));
  Unit& selected = unit();
  // 读头所在位置对着的磁铁不动；相邻的磁铁吸引读头往那个方向走半个磁道，两边都吸时不动。
  int direction = 0;
  if ((magnets_ & (1U << ((selected.halfTrack + 1) & 3U))) != 0) ++direction;
  if ((magnets_ & (1U << ((selected.halfTrack + 3) & 3U))) != 0) --direction;
  if (direction == 0) return;
  const int next = std::clamp(static_cast<int>(selected.halfTrack) + direction, 0, static_cast<int>(MAX_HALF_TRACK));
  if (static_cast<unsigned>(next) == selected.halfTrack) return;
  selected.halfTrack = static_cast<unsigned>(next);
  if (selected.drive != nullptr) selected.drive->setCylinder(track());
}

void Disk2::updateMotor() {
  for (unsigned index = 0; index < UNIT_COUNT; ++index) {
    if (units_[index].drive != nullptr) units_[index].drive->setMotor(motorOn_ && selected_ == index);
  }
}

void Disk2::refreshMedia() {
  Unit& selected = unit();
  if (selected.drive == nullptr) return;
  const std::vector<std::uint8_t>& image = selected.drive->image();
  const bool inserted = selected.drive->inserted();
  const std::uint64_t hostChanges = selected.drive->hostChangeCount();
  const bool sameMedia = image.data() == selected.imageData && image.size() == selected.imageSize && inserted == selected.imageInserted;
  // 主机一侧改了镜像：学习机正在写盘时先不处理（丢掉缓存会丢掉写到一半的磁道），写完后的下一次访问再处理
  if (sameMedia && (hostChanges == selected.hostChanges || q7_)) return;
  selected.hostChanges = hostChanges;
  selected.imageData = image.data();
  selected.imageSize = image.size();
  selected.imageInserted = inserted;
  selected.format = inserted ? chooser_(image) : std::nullopt;
  selected.woz.reset();
  if (selected.format.has_value() && selected.format->layout == disk2::Layout::woz) {
    selected.woz = disk2::parseWoz(image);
    if (!selected.woz.has_value()) selected.format.reset();
  }
  dropCaches(selected);
  readShift_ = 0;
  latchDelay_ = 0;
  headWindow_ = 0;
}

void Disk2::dropCaches(Unit& target) {
  for (auto& ring : target.rings) ring.clear();
  for (auto& ring : target.nibbleRings) ring.clear();
  target.sessionDirty = false;
  target.nibblePos = 0;
  target.nibbleTrack = NO_TRACK;
  target.lastDataAccess = scheduler_.now();
  target.latchReadValid = false;
}

void Disk2::dropAllCaches() {
  for (Unit& target : units_) dropCaches(target);
  readShift_ = 0;
  latchDelay_ = 0;
  headWindow_ = 0;
}

bool Disk2::spinning() const {
  const Unit& selected = unit();
  return motorOn_ && selected.drive != nullptr && selected.drive->exists();
}

bool Disk2::hasDisk() const {
  const Unit& selected = unit();
  return selected.drive != nullptr && selected.drive->inserted() && selected.format.has_value();
}

bool Disk2::writeProtected() const {
  const Unit& selected = unit();
  return selected.drive->writeProtected() || (selected.format.has_value() && selected.format->locked);
}

bool Disk2::bitModel() const {
  const Unit& selected = unit();
  return selected.format.has_value() && (selected.format->layout == disk2::Layout::woz || selected.format->bitRead);
}

unsigned Disk2::ringIndex() const {
  const Unit& selected = unit();
  return selected.format.has_value() && selected.format->layout == disk2::Layout::woz ? selected.halfTrack : track();
}

const disk2::WozTrack* Disk2::wozTrackAt(unsigned halfTrack) const {
  const Unit& selected = unit();
  if (!selected.woz.has_value()) return nullptr;
  const std::int16_t index = selected.woz->trackMap[std::min<std::size_t>(halfTrack * 2U, selected.woz->trackMap.size() - 1)];
  return index < 0 ? nullptr : &selected.woz->tracks[static_cast<std::size_t>(index)];
}

std::vector<std::uint8_t>& Disk2::trackBits(unsigned index) {
  Unit& selected = unit();
  std::vector<std::uint8_t>& ring = selected.rings[std::min<unsigned>(index, static_cast<unsigned>(selected.rings.size() - 1))];
  if (!ring.empty()) return ring;
  const auto makeNoise = [&ring, index] {
    // 读头读到杂波：每个磁道一圈固定的随机位。
    std::uint32_t state = 0x9E3779B9U * (index + 1U);
    ring.resize(NOISE_TRACK_BITS);
    for (auto& bit : ring) {
      state ^= state << 13;
      state ^= state >> 17;
      state ^= state << 5;
      bit = static_cast<std::uint8_t>(state & 1U);
    }
  };
  if (!hasDisk()) {
    makeNoise();
    return ring;
  }
  const std::span<const std::uint8_t> image = std::span<const std::uint8_t>(selected.drive->image()).subspan(selected.format->dataOffset);
  const disk2::Format& format = *selected.format;
  switch (format.layout) {
    case disk2::Layout::sector:
      if (index < format.trackCount) {
        ring = disk2::encodeTrack(format, index, image.subspan(index * format.trackBytes(), format.trackBytes()));
      } else {
        // 镜像之外的磁道（格式化会写到这里）：什么都没有。
        ring.assign(format.trackBits, 0);
      }
      break;
    case disk2::Layout::nibble:
      if (index < format.trackCount) {
        ring = disk2::nibblesToBits(image.subspan(index * format.trackBytes(), format.trackBytes()));
        // 一圈的位数固定：同步字节 FF 展开成 10 位会让解出的位序列比一圈长，多出的只是间隙填充，
        // 截到一圈；不足一圈时按同步字节的样子（FF 加两个 0 位）补齐。这样固定时长的格式化写入
        // 能像真机一样覆盖整圈，不会留下旧扇区。
        if (ring.size() > format.trackBits) ring.resize(format.trackBits);
        else while (ring.size() < format.trackBits) ring.push_back(ring.size() % 10 < 8 ? 1 : 0);
      } else {
        ring.assign(format.trackBits, 0);
      }
      break;
    case disk2::Layout::woz: {
      const disk2::WozTrack* track = wozTrackAt(index);
      if (track != nullptr) ring = disk2::wozTrackBits(image, *track);
      else makeNoise();
      break;
    }
  }
  return ring;
}

std::vector<std::uint8_t>& Disk2::trackNibbles(unsigned index) {
  Unit& selected = unit();
  std::vector<std::uint8_t>& ring = selected.nibbleRings[std::min<unsigned>(index, static_cast<unsigned>(selected.nibbleRings.size() - 1))];
  if (!ring.empty()) return ring;
  const disk2::Format& format = *selected.format;
  const std::span<const std::uint8_t> image = std::span<const std::uint8_t>(selected.drive->image()).subspan(format.dataOffset);
  if (format.layout == disk2::Layout::nibble) {
    // .nib 镜像里存的就是整半字节，直接用，不展开成位也不截断。
    if (index < format.trackCount) {
      const std::size_t base = static_cast<std::size_t>(index) * format.trackBytes();
      ring.assign(image.begin() + static_cast<std::ptrdiff_t>(base), image.begin() + static_cast<std::ptrdiff_t>(base + format.trackBytes()));
    } else {
      ring.assign(format.trackBytes(), 0);
    }
  } else {
    // 按扇区存放的镜像：先编成位再收拢成整半字节（同步字节 FF 是一个半字节）。
    if (index < format.trackCount) {
      ring = disk2::bitsToNibbles(disk2::encodeTrack(format, index, image.subspan(index * format.trackBytes(), format.trackBytes())));
    } else {
      ring.assign(format.trackBits / 8, 0);
    }
  }
  return ring;
}

void Disk2::nibbleDataAccess() {
  // 马达没转：锁存器保持现状（真机马达停转后数据寄存器保持）。
  if (!spinning()) return;
  Unit& selected = unit();
  const hw::MasterTime now = scheduler_.now();
  const double ticksPerCycle = ticksPerBit_ / 4.0;
  // 按整周期数算：行末拉长的周期只多出几个主时钟拍，不能让恰好 40 周期的同步字节间隔变成 41。
  const auto cycles = std::llround(static_cast<double>(now - selected.lastDataAccess) / ticksPerCycle);
  selected.lastDataAccess = now;
  if (!hasDisk()) {
    // 没有盘片：写入被忽略；读头读到杂波，每次读访问一个随机字节。
    if (q7_) return;
    weakState_ ^= weakState_ << 13;
    weakState_ ^= weakState_ >> 17;
    weakState_ ^= weakState_ << 5;
    readLatch_ = static_cast<std::uint8_t>(weakState_ >> 16);
    return;
  }
  const unsigned trackIndex = ringIndex();
  if (trackIndex != selected.nibbleTrack) {
    // 换了磁道：读头从新磁道的开头读起。
    selected.nibbleTrack = trackIndex;
    selected.nibblePos = 0;
  }
  std::vector<std::uint8_t>& nibbles = trackNibbles(trackIndex);
  const std::size_t count = nibbles.size();
  // 距上次访问超过 40 个周期：盘片转过去了几个整半字节，按半字节跳过，不会丢字节边界。
  if (cycles > 40) {
    const auto skip = static_cast<std::size_t>(cycles / 32);
    selected.nibblePos = (selected.nibblePos + skip) % count;
  }
  if (q7_) {
    // 写模式：把锁存器写到读头下的半字节，下标加一；写保护的盘不改。
    if (writeProtected()) return;
    nibbles[selected.nibblePos] = latch_;
    if (!selected.sessionDirty) {
      selected.sessionDirty = true;
      selected.sessionTrack = trackIndex;
    }
    selected.nibblePos = (selected.nibblePos + 1) % count;
    return;
  }
  const auto readCycles = selected.latchReadValid ? std::llround(static_cast<double>(now - selected.lastLatchRead) / ticksPerCycle) : std::int64_t{1'000'000'000};
  if (readCycles <= 6) {
    // 两次读挨得太近：半字节还没移完，只看得见高位（程序用它判盘片在转）；不消费半字节。
    const unsigned shift = 8U - static_cast<unsigned>(readCycles / 4);
    readLatch_ = static_cast<std::uint8_t>(nibbles[selected.nibblePos] >> shift);
    return;
  }
  readLatch_ = nibbles[selected.nibblePos];
  selected.lastLatchRead = now;
  selected.latchReadValid = true;
  selected.nibblePos = (selected.nibblePos + 1) % count;
}

void Disk2::advance() {
  Unit& selected = unit();
  const auto target = static_cast<std::int64_t>(static_cast<double>(scheduler_.now()) / ticksPerBit_);
  if (!spinning()) {
    // 盘片没转：位置不重要，锁存器保持现状（真机马达停转后数据寄存器保持）。
    selected.cursor = target;
    return;
  }
  if (target <= selected.cursor) return;
  std::vector<std::uint8_t>& ring = trackBits(ringIndex());
  const auto ringBits = static_cast<std::int64_t>(ring.size());
  // 隔了很久没访问：只补最后一段（够移位器重新同步到下一个完整字节），位置不变。
  constexpr std::int64_t RESYNC_BITS = 100;
  if (target - selected.cursor > RESYNC_BITS && !q7_) {
    selected.cursor = target - RESYNC_BITS;
    readShift_ = 0;
    latchDelay_ = 0;
    headWindow_ = 0;
  }
  // 写模式下移位器自由逐位移出，与 Q6 无关：Q6H 只是并行装入新字节，不停止移位。
  // 装入态也照常移出（真机写磁头不停），否则每个字节装入窗口里的位被丢掉，写出的半字节缺尾、磁道读不回。
  const bool writable = q7_ && hasDisk() && !writeProtected();
  for (; selected.cursor < target; ++selected.cursor) {
    const auto position = static_cast<std::size_t>(selected.cursor % ringBits);
    if (q7_) {
      // 每个位时间自由移出一位，移完后继续写 0 位。
      if (!writable) continue;
      const std::uint8_t out = static_cast<std::uint8_t>((shiftReg_ >> 7) & 1U);
      shiftReg_ = static_cast<std::uint8_t>(shiftReg_ << 1);
      ring[position] = out;
      if (!selected.sessionDirty) {
        selected.sessionDirty = true;
        selected.sessionTrack = ringIndex();
        selected.sessionStart = position;
        selected.sessionBits = 0;
      }
      ++selected.sessionBits;
      continue;
    }
    // 读：读头位窗口里连续 4 个 0 时输出弱位（.woz 盘约三成概率为 1），否则输出前一个位。
    const unsigned bit = ring[position] != 0 ? 1U : 0U;
    headWindow_ = static_cast<std::uint8_t>(((headWindow_ << 1) | bit) & 0x0FU);
    unsigned out = 0;
    if (headWindow_ != 0) {
      out = (headWindow_ >> 1) & 1U;
    } else if (selected.woz.has_value()) {
      weakState_ ^= weakState_ << 13;
      weakState_ ^= weakState_ >> 17;
      weakState_ ^= weakState_ << 5;
      out = weakState_ % 10U < 3U ? 1U : 0U;
    }
    readShift_ = ((readShift_ << 1) | out) & 0xFFU;
    // 锁存保持：新字节收满后保持约 7 微秒；移位器全 0 时延长保持，不拿 0 覆盖锁存器。
    if (latchDelay_ > 0) {
      latchDelay_ -= 4;
      if (latchDelay_ < 0) latchDelay_ = 0;
      if (readShift_ == 0) latchDelay_ += 4;
    }
    if (latchDelay_ == 0) {
      readLatch_ = static_cast<std::uint8_t>(readShift_);
      if ((readShift_ & 0x80U) != 0) {
        latchDelay_ = 7;
        readShift_ = 0;
      }
    }
  }
}

std::uint8_t Disk2::readData() { return readLatch_; }

void Disk2::finishWrite() {
  Unit& selected = unit();
  if (!selected.sessionDirty) return;
  selected.sessionDirty = false;
  if (!hasDisk()) return;
  const disk2::Format& format = *selected.format;
  hw::FloppyDrive& drive = *selected.drive;
  const unsigned sessionTrack = selected.sessionTrack;
  // 半字节模型的写直接改在半字节序列上（读缓存就是磁道的当前内容，留着继续读）。
  const bool nibbleModel = !bitModel();
  const std::vector<std::uint8_t>& ring = selected.rings[sessionTrack];
  switch (format.layout) {
    case disk2::Layout::sector: {
      if (sessionTrack >= format.trackCount) return;
      // 解码要的是位序列：半字节模型先把半字节序列还原成位（同步字节 FF 后补两个 0 位）。
      const std::vector<std::uint8_t> nibbleBits = nibbleModel ? disk2::nibblesToBits(selected.nibbleRings[sessionTrack]) : std::vector<std::uint8_t>{};
      const std::vector<std::uint8_t>& bits = nibbleModel ? nibbleBits : ring;
      for (const disk2::DecodedSector& sector : disk2::decodeTrack(format, bits)) {
        if (sector.track != sessionTrack) continue;
        const std::size_t base = format.dataOffset + (static_cast<std::size_t>(sessionTrack) * format.sectorsPerTrack + sector.logical) * disk2::SECTOR_SIZE;
        for (std::size_t index = 0; index < disk2::SECTOR_SIZE; ++index) {
          if (drive.readByte(base + index) != sector.data[index]) drive.writeByte(base + index, sector.data[index]);
        }
      }
      break;
    }
    case disk2::Layout::nibble: {
      if (sessionTrack >= format.trackCount) return;
      if (nibbleModel) {
        // .nib 的半字节序列就是磁道在镜像里的内容，整道写回。
        const std::vector<std::uint8_t>& nibbles = selected.nibbleRings[sessionTrack];
        const std::size_t base = format.dataOffset + static_cast<std::size_t>(sessionTrack) * format.trackBytes();
        for (std::size_t index = 0; index < nibbles.size(); ++index) {
          if (drive.readByte(base + index) != nibbles[index]) drive.writeByte(base + index, nibbles[index]);
        }
        break;
      }
      // 从开始写的位置起转成半字节：写入的内容可能跨过磁道数组的分界，从头转会把它一分为二
      std::vector<std::uint8_t> rotated(ring.begin() + static_cast<std::ptrdiff_t>(selected.sessionStart), ring.end());
      rotated.insert(rotated.end(), ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(selected.sessionStart));
      const std::span<const std::uint8_t> rotatedBits(rotated);
      const std::size_t writtenBits = std::min(selected.sessionBits, rotated.size());
      // 写入的内容里字节之间有空位，转出的半字节比原来少：用 FF 补在写入内容之后，不把它和后面的扇区拆开
      std::vector<std::uint8_t> nibbles = disk2::bitsToNibbles(rotatedBits.first(writtenBits));
      const std::vector<std::uint8_t> rest = disk2::bitsToNibbles(rotatedBits.subspan(writtenBits));
      nibbles.resize(std::max(nibbles.size(), disk2::NIBBLE_TRACK_BYTES > rest.size() ? disk2::NIBBLE_TRACK_BYTES - rest.size() : std::size_t{0}), 0xFF);
      nibbles.insert(nibbles.end(), rest.begin(), rest.end());
      nibbles.resize(disk2::NIBBLE_TRACK_BYTES, 0xFF);
      const std::size_t base = format.dataOffset + static_cast<std::size_t>(sessionTrack) * disk2::NIBBLE_TRACK_BYTES;
      for (std::size_t index = 0; index < nibbles.size(); ++index) {
        if (drive.readByte(base + index) != nibbles[index]) drive.writeByte(base + index, nibbles[index]);
      }
      break;
    }
    case disk2::Layout::woz: {
      const disk2::WozTrack* track = wozTrackAt(sessionTrack);
      if (track == nullptr || ring.size() != track->bitCount) return;
      // 把位反向填回镜像：最后一个字节里不属于这个磁道的位保持原样。
      for (std::size_t byte = 0; byte < (track->bitCount + 7) / 8; ++byte) {
        std::uint8_t value = drive.readByte(track->offset + byte);
        for (std::size_t bit = 0; bit < 8 && byte * 8 + bit < track->bitCount; ++bit) {
          const auto mask = static_cast<std::uint8_t>(0x80U >> bit);
          value = static_cast<std::uint8_t>(ring[byte * 8 + bit] != 0 ? (value | mask) : (value & ~mask));
        }
        if (drive.readByte(track->offset + byte) != value) drive.writeByte(track->offset + byte, value);
      }
      break;
    }
  }
}

void Disk2::onEvent(hw::MasterTime /*when*/, std::uint32_t /*tag*/) {
  motorEvent_ = hw::NO_EVENT;
  // 停转这一刻马达还在转：位级模型先把盘片推进到此刻（锁存器照常更新），再停。
  if (bitModel()) advance();
  motorOn_ = false;
  updateMotor();
  // 停转时丢掉编好的磁道：下次转起来从镜像重编，镜像在这期间被外部改动也能看到。
  dropAllCaches();
}

void Disk2::saveState(hw::StateWriter& out) const {
  for (const Unit& target : units_) {
    if (target.sessionDirty) throw shared::CoreError(hw::ERROR_STATE_UNSUPPORTED, "软驱正在写盘，写完之后再存档");
  }
  out.section(hw::stateTag("DSK2"));
  hw::saveEvent(out, scheduler_, motorEvent_);
  out.u8(magnets_);
  out.boolean(motorOn_);
  out.u32(selected_);
  out.boolean(q6_);
  out.boolean(q7_);
  out.u8(latch_);
  out.u32(readShift_);
  out.u8(readLatch_);
  out.i32(latchDelay_);
  out.u8(headWindow_);
  out.u32(weakState_);
  out.u8(shiftReg_);
  for (const Unit& target : units_) {
    out.u32(target.halfTrack);
    out.i64(target.cursor);
    out.u64(target.nibblePos);
    out.u32(target.nibbleTrack);
    out.i64(target.lastDataAccess);
    out.i64(target.lastLatchRead);
    out.boolean(target.latchReadValid);
  }
}

void Disk2::loadState(hw::StateReader& in) {
  in.section(hw::stateTag("DSK2"));
  motorEvent_ = hw::loadEvent(in, scheduler_, *this);
  magnets_ = in.u8();
  motorOn_ = in.boolean();
  selected_ = in.u32();
  if (selected_ >= UNIT_COUNT) throw hw::StateReader::corrupt("软驱的选中编号超出范围");
  q6_ = in.boolean();
  q7_ = in.boolean();
  latch_ = in.u8();
  readShift_ = in.u32();
  readLatch_ = in.u8();
  latchDelay_ = in.i32();
  headWindow_ = in.u8();
  weakState_ = in.u32();
  shiftReg_ = in.u8();
  for (Unit& target : units_) {
    target.halfTrack = in.u32();
    if (target.halfTrack > MAX_HALF_TRACK) throw hw::StateReader::corrupt("读头的位置超出范围");
    target.cursor = in.i64();
    target.nibblePos = static_cast<std::size_t>(in.u64());
    target.nibbleTrack = in.u32();
    target.lastDataAccess = in.i64();
    target.lastLatchRead = in.i64();
    target.latchReadValid = in.boolean();
    // 编好的磁道不存：丢掉，下次访问时按保存下来的位置从镜像重编
    for (auto& ring : target.rings) ring.clear();
    for (auto& ring : target.nibbleRings) ring.clear();
    target.sessionDirty = false;
  }
  updateMotor();
  for (Unit& target : units_) {
    if (target.drive != nullptr) target.drive->setCylinder(target.halfTrack / 2);
  }
}

}  // namespace ember::logic::hardware
