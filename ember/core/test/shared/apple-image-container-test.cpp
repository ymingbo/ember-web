/*
 * ------------------------------------------------------------------------
 * 名称：apple-image-container-test.cpp
 * 说明：苹果软盘镜像文件外壳与扇区顺序判定的测试：MacBinary 头与 2IMG 头给出的数据位置、
 *       数据大小换成磁道数、按第 17 道的目录链接认 DOS 顺序与 ProDOS 顺序。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-05
 * 备注：镜像都在测试内构造，不依赖外部盘片。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include "shared/disk/apple-image-container.hpp"
#include "shared/disk/apple-sector-order.hpp"

namespace {

using namespace ember::shared;

constexpr std::size_t DISK_BYTES = 35 * APPLE_TRACK_BYTES;

/** 文件顺序为 order 的镜像里，DOS 逻辑扇区 sector 的偏移。 */
std::size_t dosAt(AppleSectorOrder order, unsigned track, unsigned sector) {
  const auto& inverse = order == AppleSectorOrder::Dos ? APPLE_DOS_INVERSE : APPLE_PRODOS_INVERSE;
  return (track * 16 + inverse[APPLE_DOS_ORDER[sector]]) * 256;
}

/** 同上，ProDOS 块 block 的前半块。 */
std::size_t blockAt(AppleSectorOrder order, unsigned block) {
  const auto& inverse = order == AppleSectorOrder::Dos ? APPLE_DOS_INVERSE : APPLE_PRODOS_INVERSE;
  return ((block / 8) * 16 + inverse[APPLE_PRODOS_ORDER[2 * (block % 8)]]) * 256;
}

/** DOS 3.3 的盘：目录扇区 15 到 1 依次链接，按 order 排列扇区。 */
std::vector<std::uint8_t> dosDisk(AppleSectorOrder order) {
  std::vector<std::uint8_t> image(DISK_BYTES, 0);
  for (unsigned sector = 1; sector < 16; ++sector) image[dosAt(order, 17, sector) + 2] = static_cast<std::uint8_t>(sector - 1);
  // 卷目录表在第 0 扇区，两种顺序下位置相同
  image[17 * 4096 + 1] = 17;
  return image;
}

/** ProDOS 的盘：卷目录块 2 到 5 依次相连，按 order 排列扇区。 */
std::vector<std::uint8_t> proDosDisk(AppleSectorOrder order) {
  std::vector<std::uint8_t> image(DISK_BYTES, 0);
  for (unsigned block = 2; block <= 5; ++block) {
    image[blockAt(order, block)] = static_cast<std::uint8_t>(block == 2 ? 0 : block - 1);
    image[blockAt(order, block) + 2] = static_cast<std::uint8_t>(block == 5 ? 0 : block + 1);
  }
  return image;
}

void putLe32(std::vector<std::uint8_t>& bytes, std::size_t at, std::uint32_t value) {
  for (std::size_t index = 0; index < 4; ++index) bytes[at + index] = static_cast<std::uint8_t>(value >> (8 * index));
}

/** 2IMG 头加数据：format 0 是 DOS 顺序、1 是 ProDOS 顺序、2 是 .nib。 */
std::vector<std::uint8_t> img2File(std::uint32_t format, std::uint32_t flags, const std::vector<std::uint8_t>& data, std::uint32_t blocks = 0, std::uint32_t declaredLength = 0xFFFFFFFFU) {
  std::vector<std::uint8_t> file(64, 0);
  std::memcpy(file.data(), "2IMG", 4);
  file[8] = 64;
  putLe32(file, 12, format);
  putLe32(file, 16, flags);
  putLe32(file, 20, blocks);
  putLe32(file, 24, 64);
  putLe32(file, 28, declaredLength == 0xFFFFFFFFU ? static_cast<std::uint32_t>(data.size()) : declaredLength);
  file.insert(file.end(), data.begin(), data.end());
  return file;
}

/** MacBinary 头加数据，数据补到 128 的整数倍。 */
std::vector<std::uint8_t> macBinaryFile(const std::vector<std::uint8_t>& data) {
  std::vector<std::uint8_t> file(128, 0);
  file[1] = 4;
  file[2] = 'D';
  file[3] = 'I';
  file[4] = 'S';
  file[5] = 'K';
  file[0x7A] = 0x81;
  file[0x7B] = 0x81;
  for (std::size_t index = 0; index < 4; ++index) file[83 + index] = static_cast<std::uint8_t>(data.size() >> (8 * (3 - index)));
  file.insert(file.end(), data.begin(), data.end());
  file.resize((file.size() + 127) / 128 * 128, 0);
  return file;
}

TEST(AppleSectorOrderDetect, CatalogChainInDosOrderIsDosOrder) {
  EXPECT_EQ(detectAppleSectorOrder(dosDisk(AppleSectorOrder::Dos)), AppleSectorOrder::Dos);
}

TEST(AppleSectorOrderDetect, Dos33DiskStoredInProDosOrderIsProDosOrder) {
  // 这种盘的卷目录表在两种顺序下位置相同，只有目录链接分得出顺序
  EXPECT_EQ(detectAppleSectorOrder(dosDisk(AppleSectorOrder::ProDos)), AppleSectorOrder::ProDos);
}

TEST(AppleSectorOrderDetect, ProDosDirectoryChainDecidesTheOrderInBothLayouts) {
  EXPECT_EQ(detectAppleSectorOrder(proDosDisk(AppleSectorOrder::ProDos)), AppleSectorOrder::ProDos);
  EXPECT_EQ(detectAppleSectorOrder(proDosDisk(AppleSectorOrder::Dos)), AppleSectorOrder::Dos);
}

TEST(AppleSectorOrderDetect, BlankAndForeignContentIsUnknown) {
  EXPECT_EQ(detectAppleSectorOrder(std::vector<std::uint8_t>(DISK_BYTES, 0)), AppleSectorOrder::Unknown);
  EXPECT_EQ(detectAppleSectorOrder(std::vector<std::uint8_t>(DISK_BYTES, 0xAA)), AppleSectorOrder::Unknown);
}

TEST(AppleSectorTrackCount, AcceptsWholeTracksAndTheThirtyFiveTrackVariants) {
  EXPECT_EQ(appleSectorTrackCount(143360), 35U);
  EXPECT_EQ(appleSectorTrackCount(36 * 4096), 36U);
  EXPECT_EQ(appleSectorTrackCount(40 * 4096), 40U);
  // 残缺的镜像按整磁道取整，缺的磁道读作空白
  EXPECT_EQ(appleSectorTrackCount(143105), 34U);
  EXPECT_EQ(appleSectorTrackCount(143364), 35U);
  EXPECT_EQ(appleSectorTrackCount(143403), 35U);
  EXPECT_EQ(appleSectorTrackCount(143488), 35U);
}

TEST(AppleSectorTrackCount, RejectsOtherSizes) {
  EXPECT_EQ(appleSectorTrackCount(143104), 0U);
  EXPECT_EQ(appleSectorTrackCount(143365), 0U);
  EXPECT_EQ(appleSectorTrackCount(37 * 4096 + 1), 0U);
  EXPECT_EQ(appleSectorTrackCount(41 * 4096), 0U);
  EXPECT_EQ(appleSectorTrackCount(116480), 0U);
}

TEST(AppleContainerParse, PlainFileIsAllData) {
  const AppleContainer box = parseAppleContainer(dosDisk(AppleSectorOrder::Dos));
  EXPECT_EQ(box.dataOffset, 0U);
  EXPECT_EQ(box.dataSize, DISK_BYTES);
  EXPECT_EQ(box.declared, AppleDeclaredFormat::None);
  EXPECT_EQ(box.volume, 254);
  EXPECT_FALSE(box.locked);
}

TEST(AppleContainerParse, MacBinaryHeaderIsSkippedAndTheDataForkLengthIsUsed) {
  std::vector<std::uint8_t> data = dosDisk(AppleSectorOrder::Dos);
  std::vector<std::uint8_t> file = macBinaryFile(data);
  file.insert(file.end(), 300, 0x55);  // 数据分支之后的资源分支等附加内容
  const AppleContainer box = parseAppleContainer(file);
  EXPECT_EQ(box.dataOffset, 128U);
  EXPECT_EQ(box.dataSize, DISK_BYTES);
}

TEST(AppleContainerParse, ABootSectorThatLooksLikeAMacBinaryHeaderNeedsTheVersionBytes) {
  std::vector<std::uint8_t> image = dosDisk(AppleSectorOrder::Dos);
  image[0] = 0;
  image[1] = 4;
  EXPECT_EQ(parseAppleContainer(image).dataOffset, 0U);
}

TEST(AppleContainerParse, Img2HeaderGivesTheDeclaredFormatVolumeAndLock) {
  const AppleContainer box = parseAppleContainer(img2File(0, 0x80000000U | 0x100U | 200U, dosDisk(AppleSectorOrder::ProDos)));
  EXPECT_EQ(box.dataOffset, 64U);
  EXPECT_EQ(box.dataSize, DISK_BYTES);
  EXPECT_EQ(box.declared, AppleDeclaredFormat::DosOrder);
  EXPECT_EQ(box.volume, 200);
  EXPECT_TRUE(box.locked);
}

TEST(AppleContainerParse, Img2VolumeIsIgnoredWithoutTheValidFlag) {
  EXPECT_EQ(parseAppleContainer(img2File(0, 200U, dosDisk(AppleSectorOrder::Dos))).volume, 254);
}

TEST(AppleContainerParse, Img2ProDosDataLengthZeroUsesTheBlockCount) {
  std::vector<std::uint8_t> data = proDosDisk(AppleSectorOrder::ProDos);
  const AppleContainer box = parseAppleContainer(img2File(1, 0, data, 280, 0));
  EXPECT_EQ(box.declared, AppleDeclaredFormat::ProDosOrder);
  EXPECT_EQ(box.dataSize, 280U * 512U);
}

TEST(AppleContainerParse, Img2NibbleDataMustBeThirtyFiveNibbleTracks) {
  const AppleContainer box = parseAppleContainer(img2File(2, 0, std::vector<std::uint8_t>(35 * APPLE_NIBBLE_TRACK_BYTES, 0xFF)));
  EXPECT_EQ(box.declared, AppleDeclaredFormat::Nibble);
  EXPECT_EQ(box.dataSize, 35 * APPLE_NIBBLE_TRACK_BYTES);
  EXPECT_EQ(parseAppleContainer(img2File(2, 0, std::vector<std::uint8_t>(40 * APPLE_NIBBLE_TRACK_BYTES, 0xFF))).declared, AppleDeclaredFormat::None);
}

TEST(AppleContainerParse, Img2HeaderThatDoesNotFitIsTreatedAsPlainData) {
  std::vector<std::uint8_t> file = img2File(0, 0, dosDisk(AppleSectorOrder::Dos));
  file[10] = 2;  // 版本超过 1
  EXPECT_EQ(parseAppleContainer(file).dataOffset, 0U);
  file[10] = 1;
  putLe32(file, 28, static_cast<std::uint32_t>(DISK_BYTES + 1));  // 数据长度超出文件
  EXPECT_EQ(parseAppleContainer(file).declared, AppleDeclaredFormat::None);
}

TEST(AppleContainerParse, Img2InsideMacBinaryIsFound) {
  const AppleContainer box = parseAppleContainer(macBinaryFile(img2File(1, 0, dosDisk(AppleSectorOrder::ProDos))));
  EXPECT_EQ(box.dataOffset, 128U + 64U);
  EXPECT_EQ(box.declared, AppleDeclaredFormat::ProDosOrder);
}

}  // namespace
