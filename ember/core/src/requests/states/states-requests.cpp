/*
 * ------------------------------------------------------------------------
 * 名称：states-requests.cpp
 * 说明：states 模块的请求登记，见 states-requests.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "requests/states/states-requests.hpp"

#include <utility>

#include "contracts/states/generated/states.hpp"

namespace ember::requests::states {

namespace contract = ::ember::contracts::states;

namespace {

contract::SlotInfo slotToWire(const contract::SlotRecord& record) {
  contract::SlotInfo wire;
  wire.slot = record.slot;
  wire.used = record.used;
  if (record.used) {
    wire.savedAt = static_cast<std::int64_t>(record.savedAt);
    wire.frame = static_cast<std::int64_t>(record.frame);
  }
  return wire;
}

}  // namespace

void addStatesRequests(platform::RequestRouter& router, std::shared_ptr<contract::StateService> service) {
  router.add("states", contract::STATES_SLOTS_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseStatesSlotsParams(params, "params"));
    const auto listing = service->slots();
    contract::StatesSlotsResult result;
    result.supported = listing.supported;
    for (const auto& record : listing.slots) result.slots.push_back(slotToWire(record));
    return nlohmann::json(result);
  });
  router.add("states", contract::STATES_SAVE_SLOT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseStatesSaveSlotParams(params, "params");
    return nlohmann::json(contract::StatesSaveSlotResult{slotToWire(service->saveSlot(static_cast<int>(parsed.slot)))});
  });
  router.add("states", contract::STATES_LOAD_SLOT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseStatesLoadSlotParams(params, "params");
    service->loadSlot(static_cast<int>(parsed.slot));
    return nlohmann::json(contract::StatesLoadSlotResult{});
  });
  router.add("states", contract::STATES_SAVE_FILE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseStatesSaveFileParams(params, "params");
    service->saveFile(parsed.path);
    return nlohmann::json(contract::StatesSaveFileResult{});
  });
  router.add("states", contract::STATES_LOAD_FILE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseStatesLoadFileParams(params, "params");
    service->loadFile(parsed.path);
    return nlohmann::json(contract::StatesLoadFileResult{});
  });
  router.add("states", contract::STATES_EXPORT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseStatesExportParams(params, "params");
    const auto report = service->exportToOutput(parsed.file);
    return nlohmann::json(contract::StatesExportResult{report.file, static_cast<std::int64_t>(report.size)});
  });
  router.add("states", contract::STATES_IMPORT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseStatesImportParams(params, "params");
    service->importFromOutput(parsed.file);
    return nlohmann::json(contract::StatesImportResult{});
  });
}

}  // namespace ember::requests::states
