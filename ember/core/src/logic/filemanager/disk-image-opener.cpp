/*
 * ------------------------------------------------------------------------
 * 名称：disk-image-opener.cpp
 * 说明：认出磁盘镜像的文件系统并打开，以及空白镜像的生成。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：无。
 * ------------------------------------------------------------------------
 */

#include "logic/filemanager/disk-image-opener.hpp"

#include <algorithm>
#include <array>
#include <cstring>

#include "contracts/filemanager/filemanager-error.hpp"
#include "logic/filemanager/apple-dos-file-system.hpp"
#include "logic/filemanager/apple-image.hpp"
#include "logic/filemanager/cpm-file-system.hpp"
#include "logic/filemanager/disk-text.hpp"
#include "logic/filemanager/fat-file-system.hpp"
#include "logic/filemanager/pascal-file-system.hpp"
#include "logic/filemanager/prodos-file-system.hpp"
#include "logic/filemanager/pyramid-file-system.hpp"
#include "shared/disk/apple-image-container.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::logic::filemanager {

using ::ember::i18n::tr;
using ::ember::i18n::trf;
using ::ember::i18n::trNoop;

namespace api = contracts::filemanager;

namespace {

constexpr std::size_t PYRAMID_IMAGE_SIZE = 143360;
constexpr std::size_t FAT_SECTOR_SIZE = 512;

/** 自己持有镜像字节的文件系统：位流格式解码出来的镜像没有别的主人。 */
class OwningFileSystem final : public api::DiskFileSystem {
 public:
  explicit OwningFileSystem(std::vector<std::uint8_t> bytes) : bytes_(std::move(bytes)) {}

  std::vector<std::uint8_t>& bytes() { return bytes_; }
  void attach(std::unique_ptr<api::DiskFileSystem> inner) { inner_ = std::move(inner); }

  [[nodiscard]] const api::FileSystemTraits& traits() const override { return inner_->traits(); }
  [[nodiscard]] api::FileSystemSpace space() override { return inner_->space(); }
  [[nodiscard]] std::vector<api::DiskEntry> list(const api::EntryPath& directory) override { return inner_->list(directory); }
  void rename(const api::EntryPath& entry, const std::string& name) override { inner_->rename(entry, name); }
  void remove(const api::EntryPath& entry) override { inner_->remove(entry); }
  void move(const api::EntryPath& entry, const api::EntryPath& targetDirectory) override { inner_->move(entry, targetDirectory); }
  void makeDirectory(const api::EntryPath& directory, const std::string& name) override { inner_->makeDirectory(directory, name); }
  [[nodiscard]] api::ExportedFile readFile(const api::EntryPath& entry) override { return inner_->readFile(entry); }
  std::string writeFile(const api::EntryPath& directory, const std::string& windowsName, std::span<const std::uint8_t> content) override { return inner_->writeFile(directory, windowsName, content); }

 private:
  // 字节要比文件系统活得久，所以声明在它前面（后销毁）
  std::vector<std::uint8_t> bytes_;
  std::unique_ptr<api::DiskFileSystem> inner_;
};

/** 打开苹果格式的文件系统。 */
std::unique_ptr<api::DiskFileSystem> openApple(std::vector<std::uint8_t>& image, const AppleIdentity& identity, bool writable) {
  if (identity.kind == AppleKind::ProDos) return ProDosFileSystem::open(image, identity, writable);
  if (identity.kind == AppleKind::Pascal) return PascalFileSystem::open(image, identity);
  if (identity.kind == AppleKind::CpM) return CpmFileSystem::open(image, identity);
  // DOS 3.2 只读：列目录与导出。
  if (identity.kind == AppleKind::Dos32) return AppleDosFileSystem::open(image, identity, false);
  return AppleDosFileSystem::open(image, identity, writable);
}

/** 认不出文件系统时的格式说明：不凭大小猜格式（苹果 35 道盘与金字塔盘都是 143360 字节）；大小是苹果扇区镜像（35 到 40 道）的，说明它没有文件系统（纯数据盘、防拷贝盘）。 */
void describeUnopenable(const std::vector<std::uint8_t>& image, IdentifiedImage& result) {
  if (!image.empty() && std::all_of(image.begin(), image.end(), [](std::uint8_t byte) { return byte == 0; })) {
    result.formatId = "blank";
    result.formatName = tr("空白（未格式化）");
  } else {
    result.formatId = "unknown";
    result.formatName = shared::appleSectorTrackCount(shared::parseAppleContainer(image).dataSize) != 0 ? tr("无文件系统的数据盘") : tr("未识别");
  }
}

/** 一种 FAT 软盘的参数。 */
struct FatBlankParameters {
  const char* id;
  const char* title;
  std::uint32_t sectors;
  std::uint8_t sectorsPerCluster;
  std::uint16_t rootEntries;
  std::uint8_t media;
  std::uint16_t fatSectors;
  std::uint16_t sectorsPerTrack;
  std::uint16_t heads;
};

constexpr FatBlankParameters FAT_BLANKS[] = {{"fat1440", trNoop("3.5 英寸 1.44 MB（FAT12）"), 2880, 1, 224, 0xF0, 9, 18, 2},
                                             {"fat720", trNoop("3.5 英寸 720 KB（FAT12）"), 1440, 2, 112, 0xF9, 3, 9, 2},
                                             {"fat2880", trNoop("3.5 英寸 2.88 MB（FAT12）"), 5760, 2, 240, 0xF0, 9, 36, 2},
                                             {"fat1200", trNoop("5.25 英寸 1.2 MB（FAT12）"), 2400, 1, 224, 0xF9, 7, 15, 2},
                                             {"fat360", trNoop("5.25 英寸 360 KB（FAT12）"), 720, 2, 112, 0xFD, 2, 9, 2}};

std::vector<std::uint8_t> createFatBlank(const FatBlankParameters& parameters) {
  std::vector<std::uint8_t> image(static_cast<std::size_t>(parameters.sectors) * FAT_SECTOR_SIZE, 0);
  std::uint8_t* boot = image.data();
  boot[0] = 0xEB;
  boot[1] = 0x3C;
  boot[2] = 0x90;
  std::memcpy(boot + 3, "EMBER   ", 8);
  writeLe16(boot + 0x0B, FAT_SECTOR_SIZE);
  boot[0x0D] = parameters.sectorsPerCluster;
  writeLe16(boot + 0x0E, 1);
  boot[0x10] = 2;
  writeLe16(boot + 0x11, parameters.rootEntries);
  writeLe16(boot + 0x13, parameters.sectors);
  boot[0x15] = parameters.media;
  writeLe16(boot + 0x16, parameters.fatSectors);
  writeLe16(boot + 0x18, parameters.sectorsPerTrack);
  writeLe16(boot + 0x1A, parameters.heads);
  boot[0x26] = 0x29;
  std::memcpy(boot + 0x2B, "NO NAME    ", 11);
  std::memcpy(boot + 0x36, "FAT12   ", 8);
  // 引导代码：关中断后停机，空白盘不能启动
  boot[0x3E] = 0xFA;
  boot[0x3F] = 0xF4;
  boot[0x40] = 0xEB;
  boot[0x41] = 0xFD;
  boot[510] = 0x55;
  boot[511] = 0xAA;
  for (std::size_t copy = 0; copy < 2; ++copy) {
    std::uint8_t* fat = image.data() + (1 + copy * parameters.fatSectors) * FAT_SECTOR_SIZE;
    fat[0] = parameters.media;
    fat[1] = 0xFF;
    fat[2] = 0xFF;
  }
  return image;
}

}  // namespace

IdentifiedImage identifyImage(std::vector<std::uint8_t>& image, std::string_view extension, const api::FloppyBitstreamCodec* codec) {
  IdentifiedImage result;
  // 2IMG 头声明装的是 .nib 的文件，与带 MacBinary 头的 .nib 一样，去掉头后按 .nib 处理
  const shared::AppleContainer box = shared::parseAppleContainer(image);
  const bool nibble = extension == "nib" || box.declared == shared::AppleDeclaredFormat::Nibble;
  if (nibble || extension == "woz") {
    const std::string_view bitExtension = nibble ? "nib" : "woz";
    std::vector<std::uint8_t> stripped;
    if (nibble && (box.dataOffset != 0 || box.dataSize != image.size())) {
      stripped.assign(image.begin() + static_cast<std::ptrdiff_t>(box.dataOffset), image.begin() + static_cast<std::ptrdiff_t>(box.dataOffset + box.dataSize));
    }
    const std::vector<std::uint8_t>& bitstream = stripped.empty() ? image : stripped;
    if (codec != nullptr) {
      // 先认金字塔的盘：它的扇区号都小于 16、卷目录表也像 DOS 3.3，按苹果格式解会误认成空目录的苹果盘
      if (codec->isPyramidDisk(bitstream, bitExtension)) {
        if (std::optional<std::vector<std::uint8_t>> decoded = codec->decodePyramid(bitstream, bitExtension)) {
          auto owner = std::make_unique<OwningFileSystem>(std::move(*decoded));
          if (std::unique_ptr<PyramidFileSystem> inner = PyramidFileSystem::open(owner->bytes())) {
            result.formatId = inner->traits().formatId;
            result.formatName = inner->traits().formatName;
            owner->attach(std::move(inner));
            result.fileSystem = std::move(owner);
            return result;
          }
        }
        result.formatId = "pyramid";
        result.formatName = tr("金字塔 DOS（认不出目录）");
        return result;
      }
      if (std::optional<std::vector<std::uint8_t>> decoded = codec->decode(bitstream, bitExtension)) {
        const AppleIdentity identity = identifyApple(*decoded, "dsk");
        if (identity.kind != AppleKind::None) {
          auto owner = std::make_unique<OwningFileSystem>(std::move(*decoded));
          std::unique_ptr<api::DiskFileSystem> inner = openApple(owner->bytes(), identity, false);
          result.formatId = inner->traits().formatId;
          result.formatName = inner->traits().formatName;
          owner->attach(std::move(inner));
          result.fileSystem = std::move(owner);
          return result;
        }
      }
    }
    describeUnopenable(bitstream, result);
    return result;
  }
  const AppleIdentity apple = identifyApple(image, extension);
  if (apple.kind != AppleKind::None) {
    result.fileSystem = openApple(image, apple, true);
  } else if (std::unique_ptr<FatFileSystem> fat = FatFileSystem::open(image)) {
    result.fileSystem = std::move(fat);
  } else if (image.size() == PYRAMID_IMAGE_SIZE) {
    // 金字塔的 .dsk：扇区已按逻辑扇区号排列，只读打开
    result.fileSystem = PyramidFileSystem::open(image);
  }
  if (result.fileSystem == nullptr) {
    describeUnopenable(image, result);
    return result;
  }
  result.formatId = result.fileSystem->traits().formatId;
  result.formatName = result.fileSystem->traits().formatName;
  return result;
}

const std::vector<BlankImageKind>& blankImageKinds() {
  static const std::vector<BlankImageKind> kinds = [] {
    std::vector<BlankImageKind> result;
    for (const FatBlankParameters& parameters : FAT_BLANKS) result.push_back(BlankImageKind{parameters.id, tr(parameters.title), "img"});
    result.push_back(BlankImageKind{"appledos33", tr("5.25 英寸 140 KB（Apple DOS 3.3）"), "dsk"});
    result.push_back(BlankImageKind{"appledos33_160", tr("5.25 英寸 160 KB（Apple DOS 3.3）"), "dsk"});
    result.push_back(BlankImageKind{"prodos", tr("5.25 英寸 140 KB（ProDOS）"), "po"});
    result.push_back(BlankImageKind{"prodos_160", tr("5.25 英寸 160 KB（ProDOS）"), "po"});
    result.push_back(BlankImageKind{"pyramid", tr("5.25 英寸 140 KB（金字塔 PEC-9588）"), "dsk"});
    return result;
  }();
  return kinds;
}

std::vector<std::uint8_t> createBlankImage(const std::string& kindId) {
  for (const FatBlankParameters& parameters : FAT_BLANKS) {
    if (kindId == parameters.id) return createFatBlank(parameters);
  }
  if (kindId == "pyramid") {
    // 先格式化成空盘，直接输出 .dsk（文件按物理扇区号存放，与文件系统一致），建好就能直接用
    std::vector<std::uint8_t> image(PYRAMID_IMAGE_SIZE, 0);
    PyramidFileSystem::format(image);
    return image;
  }
  // 160 KB 的盘是 40 道，140 KB 是 35 道；每道 16 个扇区、每扇区 256 字节。
  const bool apple = kindId == "appledos33" || kindId == "appledos33_160" || kindId == "prodos" || kindId == "prodos_160";
  if (apple) {
    const unsigned tracks = (kindId == "appledos33_160" || kindId == "prodos_160") ? 40 : 35;
    const std::size_t size = static_cast<std::size_t>(tracks) * 16 * 256;
    std::vector<std::uint8_t> image(size, 0);
    std::vector<std::uint8_t> linear(size, 0);
    if (kindId == "appledos33" || kindId == "appledos33_160") {
      AppleDosFileSystem::format(linear, tracks);
      appleFromLinear(image, linear, AppleOrder::Dos, AppleOrder::Dos, tracks);
    } else {
      ProDosFileSystem::format(linear, "BLANK");
      appleFromLinear(image, linear, AppleOrder::ProDos, AppleOrder::ProDos, tracks);
    }
    return image;
  }
  throw shared::CoreError(api::ERROR_UNSUPPORTED, trf("没有这种空白镜像：{kindId}", {{"kindId", kindId}}));
}

}  // namespace ember::logic::filemanager
