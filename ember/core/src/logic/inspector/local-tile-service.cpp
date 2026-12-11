/*
 * ------------------------------------------------------------------------
 * 名称：local-tile-service.cpp
 * 说明：图块服务的实现，见 local-tile-service.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/local-tile-service.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

#include "contracts/hardware/hardware-error.hpp"
#include "contracts/inspector/inspector-error.hpp"
#include "contracts/output/screenshot-service.hpp"
#include "logic/inspector/tile-codec.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::inspector {

namespace api = contracts::inspector;
namespace hw = contracts::hardware;

namespace {

/** 一次读内存的最大字节数，与读内存请求的上限一致。 */
constexpr std::uint32_t READ_CHUNK = 1048576;
/** 一次写内存的最大字节数，与写内存请求的上限一致。 */
constexpr std::size_t WRITE_CHUNK = 65536;
/** 读入的 PNG 文件大小上限。 */
constexpr std::size_t MAX_PNG_BYTES = 32U * 1024U * 1024U;
/** 导出时最多读的字节数。 */
constexpr std::uint32_t MAX_EXPORT_BYTES = 16U * 1024U * 1024U;

[[noreturn]] void fail(std::string_view code, const std::string& message) { throw shared::CoreError(code, message); }

/** 输出文件的错误码转成 inspector 的；其余原样返回。 */
std::string translate(const std::string& code) {
  if (code == contracts::output::ERROR_INVALID_FILE_NAME) return std::string(api::ERROR_INVALID_FILE_NAME);
  if (code == contracts::output::ERROR_FILE_FAILED) return std::string(api::ERROR_FILE_FAILED);
  if (code == contracts::output::ERROR_FILE_NOT_FOUND) return std::string(api::ERROR_FILE_NOT_FOUND);
  return code;
}

template <typename Action>
auto withFileErrors(const Action& action) -> decltype(action()) {
  try {
    return action();
  } catch (const shared::CoreError& error) {
    const std::string code(error.code());
    const std::string translated = translate(code);
    if (translated == code) throw;
    throw shared::CoreError(translated, error.what());
  }
}

/** 由参数得到图块格式。 */
TileFormat formatOf(const api::TileFormatSpec& spec) {
  TileFormat format;
  if (spec.format == "1bpp") {
    format.kind = TileKind::OneBit;
  } else if (spec.format == "2bpp") {
    format.kind = TileKind::TwoBitPlanar;
  } else if (spec.format == "gb2bpp") {
    format.kind = TileKind::TwoBitInterleaved;
  } else {
    fail(api::ERROR_INVALID_TILES, "不认识的图块格式：" + spec.format + "（可用 1bpp、2bpp、gb2bpp）");
  }
  format.tileWidth = spec.tileWidth;
  format.tileHeight = spec.tileHeight;
  format.lsbFirst = spec.lsbFirst;
  return format;
}

/** 由参数得到调色板：没给时用四级灰度，给了必须是 4 个 RRGGBB。 */
TilePalette paletteOf(const std::vector<std::string>& colors) {
  if (colors.empty()) return defaultTilePalette();
  if (colors.size() != 4) fail(api::ERROR_INVALID_TILES, "palette 要给 4 个颜色，每个是 6 位十六进制 RRGGBB");
  TilePalette palette{};
  for (std::size_t index = 0; index < 4; ++index) {
    std::string text = colors[index];
    if (!text.empty() && text.front() == '#') text.erase(text.begin());
    if (text.size() != 6) fail(api::ERROR_INVALID_TILES, "颜色 " + colors[index] + " 不是 6 位十六进制 RRGGBB");
    for (std::size_t part = 0; part < 3; ++part) {
      try {
        std::size_t used = 0;
        const int value = std::stoi(text.substr(part * 2, 2), &used, 16);
        if (used != 2) throw std::invalid_argument("digits");
        palette[index][part] = static_cast<std::uint8_t>(value);
      } catch (const std::exception&) {
        fail(api::ERROR_INVALID_TILES, "颜色 " + colors[index] + " 不是 6 位十六进制 RRGGBB");
      }
    }
  }
  return palette;
}

}  // namespace

LocalTileService::LocalTileService(std::shared_ptr<api::InspectorService> inspector, std::shared_ptr<api::RomService> rom, std::shared_ptr<contracts::output::DebugFileWriter> files)
    : inspector_(std::move(inspector)), rom_(std::move(rom)), files_(std::move(files)) {}

api::TileExportReport LocalTileService::exportTiles(const api::TileExportOptions& options) {
  const TileFormat format = formatOf(options.spec);
  const TilePalette palette = paletteOf(options.spec.palette);
  if (!options.file.empty()) withFileErrors([&] { files_->validateName(options.file); });
  const auto spaces = inspector_->listSpaces();
  const auto found = std::find_if(spaces.begin(), spaces.end(), [&](const hw::MemorySpace& space) { return space.id == options.space; });
  if (found == spaces.end()) fail(hw::ERROR_UNKNOWN_SPACE, "没有这个内存空间：" + options.space);
  if (options.address >= found->size) fail(hw::ERROR_SPACE_OUT_OF_RANGE, "address 超出空间 " + options.space + "（大小 " + std::to_string(found->size) + " 字节）");
  const std::uint32_t available = static_cast<std::uint32_t>(found->size) - options.address;
  const std::uint32_t length = std::min({options.length == 0 ? available : options.length, available, MAX_EXPORT_BYTES});

  std::vector<std::uint8_t> bytes;
  bytes.reserve(length);
  for (std::uint32_t done = 0; done < length;) {
    const std::uint32_t count = std::min(READ_CHUNK, length - done);
    const auto chunk = inspector_->readMemory(options.space, options.address + done, count);
    bytes.insert(bytes.end(), chunk.begin(), chunk.end());
    done += count;
  }
  const TileImage image = renderTiles(bytes, format, options.columns, palette, options.spec.scale);
  api::TileExportReport report;
  report.width = image.width;
  report.height = image.height;
  report.tiles = image.tiles;
  report.length = length;
  report.png = withFileErrors([&] { return files_->encodePng(image.width, image.height, image.rgba); });
  if (!options.file.empty()) report.file = withFileErrors([&] { return files_->writeBytes(options.file, report.png); });
  return report;
}

api::TileImportReport LocalTileService::importTiles(const api::TileImportOptions& options) {
  const TileFormat format = formatOf(options.spec);
  const TilePalette palette = paletteOf(options.spec.palette);
  const auto decoded = withFileErrors([&] {
    files_->validateName(options.file);
    return files_->decodePng(files_->readBytes(options.file, MAX_PNG_BYTES));
  });
  const std::vector<std::uint8_t> bytes = parseTiles(decoded.rgba, decoded.width, decoded.height, format, palette, options.spec.scale);

  const auto spaces = inspector_->listSpaces();
  const auto found = std::find_if(spaces.begin(), spaces.end(), [&](const hw::MemorySpace& space) { return space.id == options.space; });
  if (found == spaces.end()) fail(hw::ERROR_UNKNOWN_SPACE, "没有这个内存空间：" + options.space);
  if (options.address > found->size || bytes.size() > found->size - options.address) {
    fail(hw::ERROR_SPACE_OUT_OF_RANGE, "图片转成 " + std::to_string(bytes.size()) + " 字节，从 " + std::to_string(options.address) + " 起写会超出空间 " + options.space + "（大小 " + std::to_string(found->size) + " 字节）");
  }
  const bool rom = !found->writable;
  if (rom && !options.space.starts_with("cart.")) fail(api::ERROR_READ_ONLY, "空间 " + options.space + " 不能写入");
  for (std::size_t done = 0; done < bytes.size(); done += WRITE_CHUNK) {
    const std::size_t count = std::min(WRITE_CHUNK, bytes.size() - done);
    const std::span<const std::uint8_t> chunk(bytes.data() + done, count);
    const auto address = static_cast<std::uint32_t>(options.address + done);
    if (rom) {
      rom_->write(options.space, address, chunk);
    } else {
      inspector_->writeMemory(options.space, address, chunk);
    }
  }
  const std::size_t perTile = format.bytesPerTile();
  return api::TileImportReport{bytes.size() / perTile, bytes.size(), rom};
}

}  // namespace ember::logic::inspector
