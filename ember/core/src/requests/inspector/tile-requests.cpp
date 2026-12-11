/*
 * ------------------------------------------------------------------------
 * 名称：tile-requests.cpp
 * 说明：inspector 模块里图块请求的登记实现：校验参数，调用图块服务，返回结果。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：tilesExport 的 data 以 nlohmann::json::binary 放在结果里，调试服务据此改发二进制帧。
 * ------------------------------------------------------------------------
 */

#include "requests/inspector/tile-requests.hpp"

#include <utility>

#include "contracts/inspector/generated/inspector.hpp"

namespace ember::requests::inspector {

namespace contract = ::ember::contracts::inspector;

namespace {

/** 默认的图块宽高、每行图块数与放大倍数，与 Schema 里的说明一致。 */
constexpr std::int64_t DEFAULT_TILE_SIZE = 8;
constexpr std::int64_t DEFAULT_COLUMNS = 16;
constexpr std::int64_t DEFAULT_SCALE = 1;

/** 导出与导入共用的格式参数。 */
template <typename Params>
contract::TileFormatSpec specOf(const Params& parsed) {
  contract::TileFormatSpec spec;
  spec.format = parsed.format.value_or("2bpp");
  spec.tileWidth = static_cast<unsigned>(parsed.tileWidth.value_or(DEFAULT_TILE_SIZE));
  spec.tileHeight = static_cast<unsigned>(parsed.tileHeight.value_or(DEFAULT_TILE_SIZE));
  spec.lsbFirst = parsed.lsbFirst.value_or(false);
  if (parsed.palette.has_value()) spec.palette = *parsed.palette;
  spec.scale = static_cast<unsigned>(parsed.scale.value_or(DEFAULT_SCALE));
  return spec;
}

}  // namespace

void addTileRequests(platform::RequestRouter& router, std::shared_ptr<contract::TileService> service) {
  router.add("inspector", contract::INSPECTOR_TILES_EXPORT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorTilesExportParams(params, "params");
    contract::TileExportOptions options;
    options.spec = specOf(parsed);
    options.space = parsed.space;
    options.address = static_cast<std::uint32_t>(parsed.address.value_or(0));
    options.length = static_cast<std::uint32_t>(parsed.length.value_or(0));
    options.columns = static_cast<unsigned>(parsed.columns.value_or(DEFAULT_COLUMNS));
    options.file = parsed.file.value_or("");
    auto report = service->exportTiles(options);
    contract::InspectorTilesExportResult result;
    result.width = report.width;
    result.height = report.height;
    result.tiles = static_cast<std::int64_t>(report.tiles);
    result.length = report.length;
    if (!report.file.empty()) result.file = report.file;
    auto json = nlohmann::json(result);
    json["data"] = nlohmann::json::binary(std::move(report.png));
    return json;
  });
  router.add("inspector", contract::INSPECTOR_TILES_IMPORT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorTilesImportParams(params, "params");
    contract::TileImportOptions options;
    options.spec = specOf(parsed);
    options.space = parsed.space;
    options.address = static_cast<std::uint32_t>(parsed.address.value_or(0));
    options.file = parsed.file;
    const auto report = service->importTiles(options);
    return nlohmann::json(contract::InspectorTilesImportResult{static_cast<std::int64_t>(report.tiles), static_cast<std::int64_t>(report.written), report.rom});
  });
}

}  // namespace ember::requests::inspector
