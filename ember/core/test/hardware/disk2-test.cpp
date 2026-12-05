/*
 * ------------------------------------------------------------------------
 * 名称：disk2-test.cpp
 * 说明：Disk II 软驱控制器的测试：非 .woz 盘的半字节索引读写（整半字节顺序读、紧读部分移位、
 *       久隔按整半字节跳过、整周期数不受行末拉长周期影响、写到读头下的半字节并写回镜像）、
 *       马达停转时锁存保持、检写保护把锁存器饱和、位级模型的移位态自由逐位写与写回镜像、
 *       .woz 盘的弱位。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：用一位一拍的调度器（一拍 = 4 个周期）与半字节镜像构造确定的读写时序；
 *       认盘函数直接给出测试格式（.nib 布局），不经过真实镜像的格式识别；
 *       马达在构造时打开（时刻 0）。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "logic/hardware/disk2/disk2.hpp"
#include "logic/hardware/floppy-drive/standard-floppy-drive.hpp"
#include "logic/hardware/scheduler/master-scheduler.hpp"

namespace {

using ember::logic::hardware::Disk2;
using ember::logic::hardware::MasterScheduler;
using ember::logic::hardware::StandardFloppyDrive;
namespace hw = ember::contracts::hardware;
namespace d2 = ember::logic::hardware::disk2;

/** 寄存器编号（与 Apple 的 $C0E0-$C0EF 对应）。 */
constexpr unsigned MOTOR_OFF = 8;
constexpr unsigned MOTOR_ON = 9;
constexpr unsigned Q6_LOW = 12;
constexpr unsigned Q6_HIGH = 13;
constexpr unsigned Q7_LOW = 14;
constexpr unsigned Q7_HIGH = 15;

/** 测试磁道一圈的位数：前 32768 位（4096 个半字节）是镜像内容，其后按同步字节的样子补齐。 */
constexpr std::size_t TEST_RING_BITS = d2::NIBBLE_TRACK_BYTES * 8;

d2::Format testFormat() {
  d2::Format format;
  format.trackCount = 35;
  format.sectorsPerTrack = 16;
  format.trackBits = TEST_RING_BITS;
  format.layout = d2::Layout::nibble;
  return format;
}

std::optional<d2::Format> chooseTest(std::span<const std::uint8_t> /*image*/) { return testFormat(); }

/** 位级读写的测试格式（金字塔学习机盘的读写方式）：布局同 testFormat，bitRead 为真。 */
std::optional<d2::Format> chooseTestBit(std::span<const std::uint8_t> /*image*/) {
  d2::Format format = testFormat();
  format.bitRead = true;
  return format;
}

/** 苹果 DOS 顺序、35 道的按扇区存放格式：磁道由编码器编出，写回时解码成扇区。 */
std::optional<d2::Format> chooseAppleDos(std::span<const std::uint8_t> /*image*/) { return d2::appleDosFormat(35); }

/** 全 0 半字节镜像：每道 4096 个半字节（trackBytes）。 */
std::vector<std::uint8_t> zeroImage() { return std::vector<std::uint8_t>(35 * 4096, 0); }

/** 0 道开头是 D5 AA 96 FF 的半字节镜像，其余全 0，供按半字节顺序读的测试。 */
std::vector<std::uint8_t> patternImage() {
  std::vector<std::uint8_t> image = zeroImage();
  image[0] = 0xD5;
  image[1] = 0xAA;
  image[2] = 0x96;
  image[3] = 0xFF;
  return image;
}

struct Rig {
  /** @param ticksPerBit 一个位占的主时钟拍数（默认 1：一拍 = 4 个周期；56 是苹果机的真实值，一个周期 14 拍）。 */
  explicit Rig(std::vector<std::uint8_t> image = zeroImage(), d2::FormatChooser chooser = chooseTest, double ticksPerBit = 1.0)
      : disk(scheduler, ticksPerBit, 1'000'000, chooser) {
    drive.insertImage(std::move(image), false, "test.nib");
    disk.attachDrive(&drive);
    disk.reset(true);
    disk.read(MOTOR_ON);
  }

  /** 读数据锁存器（Q6L 的偶地址）。 */
  std::uint8_t latch() { return disk.read(Q6_LOW).value(); }
  /** 检写保护后读锁存器（Q7L 的偶地址，与 DOS 的 $C08E,X 读法一致）。 */
  std::uint8_t wpLatch() { return disk.read(Q7_LOW).value(); }

  MasterScheduler scheduler;
  StandardFloppyDrive drive;
  Disk2 disk;
};

// ---------------------------------------------------------------- 读（半字节索引模型）

TEST(Disk2Nibble, ReadReturnsWholeNibblesInOrder) {
  Rig rig(patternImage());
  // 每 32 个周期（8 拍）读一次：每次返回一个整半字节并前进一个，永远按半字节对齐。
  rig.scheduler.advance(8);
  EXPECT_EQ(rig.latch(), 0xD5);
  rig.scheduler.advance(8);
  EXPECT_EQ(rig.latch(), 0xAA);
  rig.scheduler.advance(8);
  EXPECT_EQ(rig.latch(), 0x96);
  rig.scheduler.advance(8);
  EXPECT_EQ(rig.latch(), 0xFF);
}

TEST(Disk2Nibble, CloseReadReturnsPartialNibbleWithoutConsuming) {
  Rig rig(patternImage());
  rig.scheduler.advance(8);
  ASSERT_EQ(rig.latch(), 0xD5);  // 完整读，下标到 AA
  rig.scheduler.advance(1);  // 4 个周期，不超过 6：半字节还没移完
  EXPECT_EQ(rig.latch(), 0x01) << "AA 只移出最高位";
  rig.scheduler.advance(8);  // 距上次完整读够久：还是读到 AA，刚才的部分读不消费
  EXPECT_EQ(rig.latch(), 0xAA);
}

TEST(Disk2Nibble, LongGapSkipsWholeNibbles) {
  Rig rig(patternImage());
  rig.scheduler.advance(8);
  ASSERT_EQ(rig.latch(), 0xD5);  // 下标到 AA
  rig.scheduler.advance(11);  // 44 个周期 > 40：盘片转过 floor(44/32)=1 个整半字节（跳过 AA）
  EXPECT_EQ(rig.latch(), 0x96) << "隔得久按整半字节跳过，不丢字节边界";
}

TEST(Disk2Nibble, StretchedLineCycleDoesNotCountAsAnExtraCycle) {
  Rig rig(patternImage(), chooseTest, 56.0);
  rig.scheduler.advance(448);  // 32 个周期
  ASSERT_EQ(rig.latch(), 0xD5);  // 下标到 AA
  rig.scheduler.advance(562);  // 40 个周期加行末拉长的 2 拍：按整周期数仍是 40，不跳半字节
  EXPECT_EQ(rig.latch(), 0xAA) << "恰好 40 周期的同步字节间隔不能因拉长的周期被当成 41";
}

// ---------------------------------------------------------------- 写（半字节索引模型）

TEST(Disk2Nibble, WriteStoresNibblesAtTheReadPositionAndWritesBack) {
  Rig rig(patternImage());
  rig.scheduler.advance(8);
  ASSERT_EQ(rig.latch(), 0xD5);  // 读头在下标 1
  rig.disk.read(Q7_HIGH);  // 写模式
  rig.disk.write(Q6_HIGH, 0x12);  // 装入态：数据进锁存器
  rig.scheduler.advance(8);
  rig.disk.read(Q6_LOW);  // 数据寄存器访问：写到下标 1，下标加一
  rig.disk.write(Q6_HIGH, 0x34);
  rig.scheduler.advance(8);
  rig.disk.read(Q6_LOW);  // 写到下标 2
  rig.disk.read(Q7_LOW);  // 离开写模式：.nib 整道写回镜像
  const std::vector<std::uint8_t>& image = rig.drive.image();
  EXPECT_EQ(image[0], 0xD5) << "读头之前的半字节不动";
  EXPECT_EQ(image[1], 0x12) << "写在读到的位置上，不是按时间另算的位置";
  EXPECT_EQ(image[2], 0x34);
  EXPECT_EQ(image[3], 0xFF) << "读头之后的半字节不动";
}

TEST(Disk2Nibble, WriteProtectedDiskKeepsItsNibbles) {
  Rig rig(patternImage());
  rig.drive.setWriteProtected(true);
  rig.disk.read(Q7_HIGH);
  rig.disk.write(Q6_HIGH, 0x12);
  rig.scheduler.advance(8);
  rig.disk.read(Q6_LOW);
  rig.disk.read(Q7_LOW);
  EXPECT_EQ(rig.drive.image()[0], 0xD5) << "写保护的盘不改半字节";
}

TEST(Disk2Nibble, SectorImageWriteGoesBackToTheSector) {
  const d2::Format format = d2::appleDosFormat(35);
  Rig rig(std::vector<std::uint8_t>(format.imageSize(), 0), chooseAppleDos);
  // 第 0 道的逻辑扇区 3 写成递增值：用编码器编出这一圈，再按半字节逐个写进去（每个 32 个周期）。
  std::vector<std::uint8_t> sectors(format.trackBytes(), 0);
  for (std::size_t index = 0; index < d2::SECTOR_SIZE; ++index) sectors[3 * d2::SECTOR_SIZE + index] = static_cast<std::uint8_t>(index);
  const std::vector<std::uint8_t> nibbles = d2::bitsToNibbles(d2::encodeTrack(format, 0, sectors));
  rig.disk.read(Q7_HIGH);
  for (const std::uint8_t nibble : nibbles) {
    rig.disk.write(Q6_HIGH, nibble);
    rig.scheduler.advance(8);
    rig.disk.read(Q6_LOW);
  }
  rig.disk.read(Q7_LOW);  // 离开写模式：半字节还原成位，解出扇区写回镜像
  const std::vector<std::uint8_t>& image = rig.drive.image();
  for (std::size_t index = 0; index < d2::SECTOR_SIZE; ++index) {
    ASSERT_EQ(image[3 * d2::SECTOR_SIZE + index], static_cast<std::uint8_t>(index)) << "偏移 " << index;
    ASSERT_EQ(image[2 * d2::SECTOR_SIZE + index], 0) << "相邻扇区不受影响，偏移 " << index;
  }
}

TEST(Disk2Lss, MotorOffHoldsTheLatchAndWriteProtectCheck) {
  Rig rig;
  rig.disk.read(MOTOR_OFF);  // 马达关：延迟停转
  rig.scheduler.advance(2'000'000);  // 超过延迟，真正停转
  const std::uint8_t held = rig.latch();
  rig.scheduler.advance(500'000);
  EXPECT_EQ(rig.latch(), held) << "马达停转后数据寄存器保持现状";
  rig.disk.read(Q6_HIGH);
  EXPECT_EQ(rig.wpLatch(), held) << "停转时检写保护也不改锁存器";
  rig.disk.read(MOTOR_ON);
  rig.drive.setWriteProtected(true);
  rig.disk.read(Q6_HIGH);
  EXPECT_EQ(rig.wpLatch(), 0xFF) << "转动中检写保护：写保护盘饱和为全 1";
  rig.drive.setWriteProtected(false);
  rig.disk.read(Q6_HIGH);
  EXPECT_EQ(rig.wpLatch(), 0x00) << "没贴写保护饱和为全 0";
}

// ---------------------------------------------------------------- 写（位级模型）

TEST(Disk2Lss, ShiftWritePutsBitsOnTheTrackAndWritesBack) {
  Rig rig(zeroImage(), chooseTestBit);
  rig.disk.read(Q7_HIGH);  // 写模式
  rig.disk.write(Q6_HIGH, 0xD5);  // 装入态：数据进锁存器与移位器
  rig.disk.read(Q6_LOW);  // 切到移位态，此刻在位 0
  rig.scheduler.advance(8);  // 自由移出 8 位：位 0 到 7 写成 D5
  rig.disk.write(Q6_HIGH, 0xAA);  // 装入下一个字节（位 8）
  rig.disk.read(Q6_LOW);
  rig.scheduler.advance(8);  // 位 8 到 15 写成 AA
  rig.scheduler.advance(1);  // 移位器已空：位 16 写 0
  rig.disk.read(Q7_LOW);  // 离开写模式：磁道转成半字节写回镜像
  const std::vector<std::uint8_t>& image = rig.drive.image();
  // 写过的 17 位是 11010101 10101010 0：从第一个 1 位起每 8 位一个半字节。
  EXPECT_EQ(image[0], 0xD5);
  EXPECT_EQ(image[1], 0xAA);
  EXPECT_EQ(image[2], 0xFF) << "写过的内容不足整道时用 FF 补在后面";
  EXPECT_EQ(image[15], 0xFF);
}

TEST(Disk2Lss, WriteModeShiftsEvenWhileLoadModeIsHeld) {
  Rig rig(zeroImage(), chooseTestBit);
  rig.disk.read(Q7_HIGH);
  rig.disk.write(Q6_HIGH, 0xD5);  // 装入态保持不切换回 Q6L
  rig.scheduler.advance(8);  // 真机写磁头不停：装入态也照常移出这 8 位
  rig.disk.read(Q7_LOW);
  const std::vector<std::uint8_t>& image = rig.drive.image();
  EXPECT_EQ(image[0], 0xD5) << "写模式下移位与 Q6 无关，装入态停顿不得丢掉半字节的尾位";
}

// ---------------------------------------------------------------- .woz 弱位

/** 造一个最小的 WOZ1 文件：0 道只有开头 4 个 1 位，其余全 0（弱位区）。 */
std::vector<std::uint8_t> weakWoz() {
  std::vector<std::uint8_t> file;
  const auto append = [&file](std::initializer_list<std::uint8_t> bytes) { file.insert(file.end(), bytes); };
  append({'W', 'O', 'Z', '1', 0xFF, 0x0A, 0x0D, 0x0A, 0, 0, 0, 0});
  // INFO 块（60 字节）：盘片类型在偏移 1，1 是 5.25 英寸。
  append({'I', 'N', 'F', 'O', 60, 0, 0, 0});
  const std::size_t infoAt = file.size();
  file.insert(file.end(), 60, 0);
  file[infoAt + 1] = 1;
  // TMAP 块（160 字节）：只有第 0 项指向 0 号磁道。
  append({'T', 'M', 'A', 'P', 160, 0, 0, 0});
  const std::size_t mapAt = file.size();
  file.insert(file.end(), 160, 0xFF);
  file[mapAt] = 0;
  // TRKS 块：一个磁道记录 6656 字节，前 4 位是 1，位数 64 记在偏移 6648。
  append({'T', 'R', 'K', 'S', 0x00, 0x1A, 0, 0});
  const std::size_t trackAt = file.size();
  file.insert(file.end(), 6656, 0);
  file[trackAt] = 0xF0;
  file[trackAt + 6648] = 64;
  return file;
}

TEST(Disk2Lss, WozWeakBitsRandomizeAfterFourZeroBits) {
  MasterScheduler scheduler;
  StandardFloppyDrive drive;
  Disk2 disk(scheduler, 1.0, 1'000'000, d2::appleFormatOf);
  drive.insertImage(weakWoz(), false, "test.woz");
  disk.attachDrive(&drive);
  disk.reset(true);
  disk.read(MOTOR_ON);
  // 开头 4 个 1 位经窗口延迟一位输出：第 9 位收满 11110000。
  scheduler.advance(9);
  EXPECT_EQ(disk.read(Q6_LOW).value(), 0xF0);
  // 之后进入全 0 的弱位区：读头窗口全 0，输出约三成为 1 的随机位；
  // 锁存器不会像确定性全 0 盘那样永远停在 F0。
  bool leftF0 = false;
  for (int round = 0; round < 25 && !leftF0; ++round) {
    scheduler.advance(8);
    if (disk.read(Q6_LOW).value() != 0xF0) leftF0 = true;
  }
  EXPECT_TRUE(leftF0) << "弱位区应读出随机的位，不是恒定的值";
}

}  // namespace