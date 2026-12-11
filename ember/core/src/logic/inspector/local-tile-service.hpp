/*
 * ------------------------------------------------------------------------
 * 名称：local-tile-service.hpp
 * 说明：图块服务的实现：经检查器读写内存，经 ROM 改写服务写 ROM，用图块编解码画图与转回字节。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>

#include "contracts/inspector/inspector-service.hpp"
#include "contracts/inspector/rom-service.hpp"
#include "contracts/inspector/tile-service.hpp"
#include "contracts/output/debug-file-writer.hpp"

namespace ember::logic::inspector {

/** 图块服务。 */
class LocalTileService final : public contracts::inspector::TileService {
 public:
  LocalTileService(std::shared_ptr<contracts::inspector::InspectorService> inspector, std::shared_ptr<contracts::inspector::RomService> rom, std::shared_ptr<contracts::output::DebugFileWriter> files);

  contracts::inspector::TileExportReport exportTiles(const contracts::inspector::TileExportOptions& options) override;
  contracts::inspector::TileImportReport importTiles(const contracts::inspector::TileImportOptions& options) override;

 private:
  std::shared_ptr<contracts::inspector::InspectorService> inspector_;
  std::shared_ptr<contracts::inspector::RomService> rom_;
  std::shared_ptr<contracts::output::DebugFileWriter> files_;
};

}  // namespace ember::logic::inspector
