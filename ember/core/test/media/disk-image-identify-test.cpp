/*
 * ------------------------------------------------------------------------
 * 名称：disk-image-identify-test.cpp
 * 说明：磁盘镜像识别的测试：35 道的盘存放在 40 道容器里仍按 DOS 3.3 认出、Apple Pascal 盘能列目录
 *       与导出、Apple CP/M 盘能列目录与导出（含多个范围的文件）且目录里有垃圾的盘不冒充、认不出的 140K 镜像标“未识别”而不冒充金字塔、DOS 3.3 的盘存成 ProDOS 顺序时按目录
 *       链接认出顺序、变体大小、2IMG 头与 MacBinary 头。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-28
 * 备注：镜像都在测试内构造，不依赖外部盘片。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "logic/filemanager/apple-dos-file-system.hpp"
#include "logic/filemanager/apple-image.hpp"
#include "logic/filemanager/disk-image-opener.hpp"
#include "logic/filemanager/disk-text.hpp"
#include "shared/disk/apple-sector-order.hpp"
#include "shared/errors/core-error.hpp"

namespace {

using namespace ember::logic::filemanager;

constexpr std::size_t SECTOR = 256;
constexpr std::size_t TRACK = 16 * SECTOR;

/** DOS 顺序的 .dsk 里，Apple CP/M 第 track 道的第 record 条记录（128 字节）：逻辑扇区 n 在物理扇区 (3 × n) % 16，每个扇区两条记录。 */
std::uint8_t* cpmRecord(std::vector<std::uint8_t>& image, unsigned track, unsigned record) {
  const unsigned physical = ((record >> 1) * 3U) % 16U;
  const unsigned fileSector = ember::shared::APPLE_DOS_INVERSE[physical];
  return image.data() + (static_cast<std::size_t>(track) * 16 + fileSector) * SECTOR + (record & 1U) * 128;
}

/** 数据块（1024 字节，8 条记录，从第 3 道起算）里的第 index 条记录。 */
std::uint8_t* cpmBlockRecord(std::vector<std::uint8_t>& image, unsigned block, unsigned index) { return cpmRecord(image, 3 + block / 4, (block % 4) * 8 + index); }

TEST(DiskImageIdentify, A35TrackDosDiskInsideA40TrackContainerIsStillDos33) {
  std::vector<std::uint8_t> linear(35 * TRACK, 0);
  AppleDosFileSystem::format(linear, 35);
  std::vector<std::uint8_t> image(40 * TRACK, 0);
  appleFromLinear(image, linear, AppleOrder::Dos, AppleOrder::Dos, 35);
  const AppleIdentity identity = identifyApple(image, "dsk");
  EXPECT_EQ(identity.kind, AppleKind::Dos33);
  EXPECT_EQ(identity.tracks, 35U) << "道数按卷目录表里的记载，不是容器大小";
  const IdentifiedImage opened = identifyImage(image, "dsk", nullptr);
  ASSERT_NE(opened.fileSystem, nullptr);
  EXPECT_EQ(opened.formatId, "appledos33");
  EXPECT_EQ(opened.fileSystem->space().capacity, 35U * TRACK);
}

TEST(DiskImageIdentify, ApplePascalDiskListsAndExportsItsFiles) {
  std::vector<std::uint8_t> linear(35 * TRACK, 0);
  std::uint8_t* header = linear.data() + 2 * 512;
  writeLe16(header, 0);
  writeLe16(header + 2, 6);
  writeLe16(header + 4, 0);
  header[6] = 4;
  header[7] = 'T'; header[8] = 'E'; header[9] = 'S'; header[10] = 'T';
  writeLe16(header + 14, 280);
  writeLe16(header + 16, 1);
  std::uint8_t* entry = header + 22;
  writeLe16(entry, 0);      // 最后一块占满
  writeLe16(entry + 2, 0);  // 没有日期
  writeLe16(entry + 4, 6);  // 起始块
  writeLe16(entry + 6, 8);  // 结束块（不含）
  writeLe16(entry + 8, 5);  // DATA
  entry[10] = 9;
  const char name[] = "HELLO.TXT";
  for (int i = 0; i < 9; ++i) entry[11 + i] = static_cast<std::uint8_t>(name[i]);
  for (std::size_t i = 0; i < 2 * 512; ++i) linear[6 * 512 + i] = static_cast<std::uint8_t>(i % 251);
  std::vector<std::uint8_t> image(35 * TRACK, 0);
  appleFromLinear(image, linear, AppleOrder::Dos, AppleOrder::ProDos, 35);

  const IdentifiedImage opened = identifyImage(image, "dsk", nullptr);
  ASSERT_NE(opened.fileSystem, nullptr);
  EXPECT_EQ(opened.formatId, "pascal");
  EXPECT_FALSE(opened.fileSystem->traits().writable);
  const auto entries = opened.fileSystem->list({});
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_EQ(entries[0].name, "HELLO.TXT");
  EXPECT_EQ(entries[0].type, "DATA");
  EXPECT_EQ(entries[0].size, 1024);
  EXPECT_TRUE(entries[0].modified.empty());
  const auto file = opened.fileSystem->readFile({"HELLO.TXT"});
  ASSERT_EQ(file.data.size(), 1024U);
  EXPECT_EQ(file.data[0], 0);
  EXPECT_EQ(file.data[251], 0);
  EXPECT_EQ(file.data[252], 1);
}

TEST(DiskImageIdentify, AppleCpmDiskListsAndExportsItsFilesIncludingMultiExtentOnes) {
  std::vector<std::uint8_t> image(35 * TRACK, 0);
  // 目录（块 0、1 即第 3 道的 16 条记录）先全部填成空项
  for (unsigned record = 0; record < 16; ++record) std::fill_n(cpmRecord(image, 3, record), 128, 0xE5);
  const auto setEntry = [&](unsigned slot, unsigned user, const char* name, unsigned extent, unsigned records, std::initializer_list<unsigned> blocks) {
    std::uint8_t* entry = cpmRecord(image, 3, slot / 4) + (slot % 4) * 32;
    std::fill_n(entry, 32, 0);
    entry[0] = static_cast<std::uint8_t>(user);
    for (int i = 0; i < 11; ++i) entry[1 + i] = static_cast<std::uint8_t>(name[i]);
    entry[12] = static_cast<std::uint8_t>(extent);
    entry[15] = static_cast<std::uint8_t>(records);
    unsigned at = 16;
    for (const unsigned block : blocks) entry[at++] = static_cast<std::uint8_t>(block);
  };
  setEntry(0, 0, "HELLO   TXT", 0, 3, {2});
  cpmRecord(image, 3, 0)[1] |= 0x80;  // 文件名第 1 字节的最高位：只读
  setEntry(1, 0, "BIG     DAT", 0, 128, {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18});
  setEntry(2, 0, "BIG     DAT", 1, 2, {19});
  setEntry(3, 2, "NOTE    TXT", 0, 1, {20});
  setEntry(4, 0x1F, "cp/m    sys", 0, 0, {0x80, 0x81, 0x82});
  for (std::uint32_t block = 2; block <= 20; ++block) {
    for (unsigned index = 0; index < 8; ++index) std::fill_n(cpmBlockRecord(image, block, index), 128, static_cast<std::uint8_t>(block));
  }

  const AppleIdentity identity = identifyApple(image, "dsk");
  EXPECT_EQ(identity.kind, AppleKind::CpM);
  EXPECT_EQ(identity.fileOrder, AppleOrder::Dos);
  const IdentifiedImage opened = identifyImage(image, "dsk", nullptr);
  ASSERT_NE(opened.fileSystem, nullptr);
  EXPECT_EQ(opened.formatId, "cpm");
  EXPECT_EQ(opened.formatName, "Apple CP/M");
  EXPECT_FALSE(opened.fileSystem->traits().writable);
  const auto entries = opened.fileSystem->list({});
  ASSERT_EQ(entries.size(), 3U);
  EXPECT_EQ(entries[0].name, "HELLO.TXT");
  EXPECT_EQ(entries[0].type, "TXT");
  EXPECT_EQ(entries[0].size, 3 * 128);
  EXPECT_TRUE(entries[0].locked);
  EXPECT_EQ(entries[1].name, "BIG.DAT");
  EXPECT_EQ(entries[1].size, (128 + 2) * 128) << "文件大小 = 最后一个范围的起始记录 + 它的记录数";
  EXPECT_FALSE(entries[1].locked);
  EXPECT_EQ(entries[2].name, "2:NOTE.TXT") << "用户号不是 0 的文件名前加用户号";

  const auto hello = opened.fileSystem->readFile({"hello.txt"});
  EXPECT_EQ(hello.name, "HELLO.TXT");
  ASSERT_EQ(hello.data.size(), 384U);
  EXPECT_EQ(hello.data.front(), 2);
  EXPECT_EQ(hello.data.back(), 2);
  const auto big = opened.fileSystem->readFile({"BIG.DAT"});
  ASSERT_EQ(big.data.size(), static_cast<std::size_t>(130 * 128));
  EXPECT_EQ(big.data[0], 3);
  EXPECT_EQ(big.data[127 * 128], 18) << "第一个范围的最后一条记录在块 18";
  EXPECT_EQ(big.data[128 * 128], 19) << "第二个范围接在第 128 条记录之后";

  const auto space = opened.fileSystem->space();
  EXPECT_EQ(space.capacity, 126U * 1024);
  EXPECT_EQ(space.free, (126U - 19) * 1024);
  EXPECT_THROW((void)opened.fileSystem->readFile({"MISSING.TXT"}), ember::shared::CoreError);
  EXPECT_THROW(opened.fileSystem->remove({"HELLO.TXT"}), ember::shared::CoreError);
}

TEST(DiskImageIdentify, AFormattedEmptyAppleCpmDiskAndAFortyTrackOneAreRecognized) {
  for (const unsigned tracks : {35U, 40U}) {
    std::vector<std::uint8_t> image(tracks * TRACK, 0);
    for (unsigned record = 0; record < 16; ++record) std::fill_n(cpmRecord(image, 3, record), 128, 0xE5);
    const IdentifiedImage opened = identifyImage(image, "dsk", nullptr);
    ASSERT_NE(opened.fileSystem, nullptr) << tracks;
    EXPECT_EQ(opened.formatId, "cpm");
    EXPECT_TRUE(opened.fileSystem->list({}).empty());
    EXPECT_EQ(opened.fileSystem->space().capacity, static_cast<std::uint64_t>((tracks - 3) * 4 - 2) * 1024);
  }
}

TEST(DiskImageIdentify, ADiskWhoseDirectoryHoldsGarbageIsNotTakenForCpm) {
  // 只有个别目录项像样、其余是垃圾（如纯数据的字库盘），不冒充 CP/M
  std::vector<std::uint8_t> image(40 * TRACK, 0);
  for (std::size_t i = 0; i < image.size(); ++i) image[i] = static_cast<std::uint8_t>(i * 7 + 3);
  for (unsigned record = 0; record < 16; ++record) std::fill_n(cpmRecord(image, 3, record), 128, 0xE5);
  std::uint8_t* entry = cpmRecord(image, 3, 0);
  std::fill_n(entry, 32, 0);
  std::memcpy(entry + 1, "CCB     DAT", 11);
  cpmRecord(image, 3, 5)[32] = 0x41;
  const IdentifiedImage opened = identifyImage(image, "dsk", nullptr);
  EXPECT_EQ(opened.fileSystem, nullptr);
  EXPECT_EQ(opened.formatId, "unknown");
}

TEST(DiskImageIdentify, AnUnrecognizable140KImageIsADataDiskNotPyramid) {
  std::vector<std::uint8_t> image(35 * TRACK, 0xAA);
  const IdentifiedImage opened = identifyImage(image, "dsk", nullptr);
  EXPECT_EQ(opened.fileSystem, nullptr);
  EXPECT_EQ(opened.formatId, "unknown");
  EXPECT_EQ(opened.formatName, "无文件系统的数据盘");
}

TEST(DiskImageIdentify, AnUnrecognizableImageOfAnotherSizeIsJustUnrecognized) {
  std::vector<std::uint8_t> image(100000, 0xAA);
  const IdentifiedImage opened = identifyImage(image, "img", nullptr);
  EXPECT_EQ(opened.fileSystem, nullptr);
  EXPECT_EQ(opened.formatId, "unknown");
  EXPECT_EQ(opened.formatName, "未识别");
}

/** 格式化好的 35 道 DOS 3.3 空盘，扇区在文件里按 fileOrder 排列。 */
std::vector<std::uint8_t> blankDos33(AppleOrder fileOrder) {
  std::vector<std::uint8_t> linear(35 * TRACK, 0);
  AppleDosFileSystem::format(linear, 35);
  std::vector<std::uint8_t> image(35 * TRACK, 0);
  appleFromLinear(image, linear, fileOrder, AppleOrder::Dos, 35);
  return image;
}

/** 2IMG 头（DOS 顺序）加数据。 */
std::vector<std::uint8_t> img2Wrapped(const std::vector<std::uint8_t>& data) {
  std::vector<std::uint8_t> file(64, 0);
  file[0] = '2';
  file[1] = 'I';
  file[2] = 'M';
  file[3] = 'G';
  file[8] = 64;
  file[24] = 64;
  for (std::size_t index = 0; index < 4; ++index) file[28 + index] = static_cast<std::uint8_t>(data.size() >> (8 * index));
  file.insert(file.end(), data.begin(), data.end());
  return file;
}

TEST(DiskImageIdentify, Dos33DiskStoredInProDosOrderIsFoundByItsDirectoryChainNotTheExtension) {
  // 卷目录表在两种顺序下位置相同，.dsk 默认按 DOS 顺序试会把目录读错
  const AppleIdentity identity = identifyApple(blankDos33(AppleOrder::ProDos), "dsk");
  EXPECT_EQ(identity.kind, AppleKind::Dos33);
  EXPECT_EQ(identity.fileOrder, AppleOrder::ProDos);
  EXPECT_EQ(identifyApple(blankDos33(AppleOrder::Dos), "po").fileOrder, AppleOrder::Dos) << "内容认得出顺序时不听扩展名";
}

TEST(DiskImageIdentify, VariantSizesAndExtraTracksAreStillTheSameDisk) {
  std::vector<std::uint8_t> withTrailer = blankDos33(AppleOrder::Dos);
  withTrailer.resize(143403, 0);
  EXPECT_EQ(identifyApple(withTrailer, "dsk").kind, AppleKind::Dos33);
  std::vector<std::uint8_t> tracks36 = blankDos33(AppleOrder::Dos);
  tracks36.resize(36 * TRACK, 0);
  const AppleIdentity identity = identifyApple(tracks36, "dsk");
  EXPECT_EQ(identity.kind, AppleKind::Dos33);
  EXPECT_EQ(identity.tracks, 35U);
}

TEST(DiskImageIdentify, Img2WrappedDiskKeepsItsHeaderWhenAFileIsWritten) {
  std::vector<std::uint8_t> file = img2Wrapped(blankDos33(AppleOrder::Dos));
  const std::vector<std::uint8_t> header(file.begin(), file.begin() + 64);
  const IdentifiedImage opened = identifyImage(file, "2mg", nullptr);
  ASSERT_NE(opened.fileSystem, nullptr);
  EXPECT_EQ(opened.formatId, "appledos33");
  const std::vector<std::uint8_t> content(300, 0x41);
  opened.fileSystem->writeFile({}, "HELLO.TXT", content);
  EXPECT_TRUE(std::equal(header.begin(), header.end(), file.begin())) << "文件头不动";
  const IdentifiedImage reopened = identifyImage(file, "2mg", nullptr);
  ASSERT_NE(reopened.fileSystem, nullptr);
  const auto entries = reopened.fileSystem->list({});
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_EQ(reopened.fileSystem->readFile({entries[0].name}).data, content);
}

TEST(DiskImageIdentify, MacBinaryWrappedDiskIsOpenedPastTheHeader) {
  const std::vector<std::uint8_t> disk = blankDos33(AppleOrder::ProDos);
  std::vector<std::uint8_t> file(128, 0);
  file[1] = 4;
  file[0x7A] = 0x81;
  file[0x7B] = 0x81;
  file.insert(file.end(), disk.begin(), disk.end());
  const AppleIdentity identity = identifyApple(file, "dsk");
  EXPECT_EQ(identity.kind, AppleKind::Dos33);
  EXPECT_EQ(identity.dataOffset, 128U);
  EXPECT_EQ(identity.fileOrder, AppleOrder::ProDos);
}

}  // namespace