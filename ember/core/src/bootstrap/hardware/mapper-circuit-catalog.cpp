/*
 * ------------------------------------------------------------------------
 * 名称：mapper-circuit-catalog.cpp
 * 说明：组装根：电路目录的实现，见 mapper-circuit-catalog.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-18
 * 备注：无
 * ------------------------------------------------------------------------
 */

#include "bootstrap/hardware/mapper-circuit-catalog.hpp"

#include <string>

#include "logic/hardware/mapper-chips/bitmap-text/bitmap-text.hpp"
#include "logic/hardware/mapper-chips/mmc2/mmc2.hpp"
#include "logic/hardware/mapper-chips/mmc3/mmc3.hpp"
#include "logic/hardware/mapper-chips/nametable-band/nametable-band.hpp"
#include "logic/hardware/mapper-chips/nametable-font/nametable-font.hpp"
#include "logic/hardware/mapper-chips/nametable-pattern/nametable-pattern.hpp"
#include "logic/hardware/mapper-chips/nametable-quarter/nametable-quarter.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::bootstrap::hardware {

bool StandardCircuitCatalog::knows(std::string_view type) const { return type == "mmc3" || type == "mmc2" || type == "mmc4" || type == "nametable-pattern" || type == "nametable-font" || type == "nametable-band" || type == "nametable-quarter" || type == "bitmap-text"; }

std::unique_ptr<contracts::hardware::MapperCircuit> StandardCircuitCatalog::create(std::string_view type, contracts::hardware::IrqLine& irq, const contracts::hardware::CircuitOptions& options) const {
  using logic::hardware::mapper_chips::Mmc2;
  if (type == "mmc3") return std::make_unique<logic::hardware::mapper_chips::Mmc3>(irq, options.revA);
  if (type == "mmc2") return std::make_unique<Mmc2>(Mmc2::Model::Mmc2);
  if (type == "mmc4") return std::make_unique<Mmc2>(Mmc2::Model::Mmc4);
  if (type == "nametable-pattern") return std::make_unique<logic::hardware::mapper_chips::NametablePattern>();
  if (type == "nametable-font") return std::make_unique<logic::hardware::mapper_chips::NametableFont>();
  if (type == "nametable-band") return std::make_unique<logic::hardware::mapper_chips::NametableBand>();
  if (type == "nametable-quarter") return std::make_unique<logic::hardware::mapper_chips::NametableQuarter>();
  if (type == "bitmap-text") return std::make_unique<logic::hardware::mapper_chips::BitmapText>();
  throw shared::CoreError(contracts::hardware::ERROR_CIRCUIT_UNKNOWN, "没有这种电路：" + std::string(type));
}

}  /* namespace ember::bootstrap::hardware */
