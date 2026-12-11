/*
 * ------------------------------------------------------------------------
 * 名称：cheats-requests.cpp
 * 说明：cheats 模块的请求登记，见 cheats-requests.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "requests/cheats/cheats-requests.hpp"

#include <utility>

#include "contracts/cheats/cheat-error.hpp"
#include "contracts/cheats/generated/cheats.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::requests::cheats {

using ::ember::i18n::tr;

namespace contract = ::ember::contracts::cheats;

namespace {

/** Schema 已限定取值，其余只有 any。 */
contract::SearchCompare parseSearchCompare(const std::string& name) {
  static const std::pair<const char*, contract::SearchCompare> NAMES[] = {
      {"equal", contract::SearchCompare::Equal},         {"notEqual", contract::SearchCompare::NotEqual},   {"greater", contract::SearchCompare::Greater},     {"greaterEqual", contract::SearchCompare::GreaterEqual},
      {"less", contract::SearchCompare::Less},           {"lessEqual", contract::SearchCompare::LessEqual}, {"changed", contract::SearchCompare::Changed},     {"unchanged", contract::SearchCompare::Unchanged},
      {"increased", contract::SearchCompare::Increased}, {"decreased", contract::SearchCompare::Decreased}};
  for (const auto& [text, compare] : NAMES) {
    if (name == text) return compare;
  }
  return contract::SearchCompare::Any;
}

const char* kindName(contract::CheatKind kind) { return kind == contract::CheatKind::Patch ? "patch" : "freeze"; }

contract::CheatInfo cheatToWire(const contract::CheatEntry& entry) {
  contract::CheatInfo wire;
  wire.id = entry.id;
  wire.kind = kindName(entry.spec.kind);
  wire.address = entry.spec.address;
  wire.value = entry.spec.value;
  wire.width = entry.spec.width;
  if (entry.spec.compare.has_value()) wire.compare = *entry.spec.compare;
  if (!entry.spec.name.empty()) wire.name = entry.spec.name;
  if (!entry.spec.code.empty()) wire.code = entry.spec.code;
  wire.enabled = entry.enabled;
  return wire;
}

contract::SearchStatus searchToWire(const contract::SearchProgress& progress) {
  contract::SearchStatus wire;
  wire.id = progress.id;
  wire.width = progress.options.width;
  wire.isSigned = progress.options.isSigned;
  wire.count = static_cast<std::int64_t>(progress.count);
  return wire;
}

/** add 的参数换成金手指的内容：给了 code 就由核心解码，其余的字段都不能再给。 */
contract::CheatSpec specOf(contract::CheatService& service, const contract::CheatsAddParams& parsed) {
  contract::CheatSpec spec;
  spec.name = parsed.name.value_or("");
  if (parsed.code.has_value()) {
    if (parsed.kind.has_value() || parsed.address.has_value() || parsed.value.has_value() || parsed.width.has_value() || parsed.compare.has_value()) {
      throw shared::CoreError(contract::ERROR_INVALID_CHEAT, tr("给了 code 就不要再给 kind、address、value、width、compare"));
    }
    const auto decoded = service.decode(*parsed.code);
    spec.kind = decoded.kind;
    spec.address = decoded.address;
    spec.value = decoded.value;
    spec.width = decoded.width;
    spec.compare = decoded.compare;
    spec.code = *parsed.code;
    return spec;
  }
  if (!parsed.address.has_value() || !parsed.value.has_value()) throw shared::CoreError(contract::ERROR_INVALID_CHEAT, tr("要给 address 与 value，或者只给 code"));
  spec.kind = parsed.kind.value_or("freeze") == "patch" ? contract::CheatKind::Patch : contract::CheatKind::Freeze;
  spec.address = static_cast<std::uint16_t>(*parsed.address);
  spec.value = static_cast<std::uint32_t>(*parsed.value);
  spec.width = static_cast<unsigned>(parsed.width.value_or(1));
  if (parsed.compare.has_value()) spec.compare = static_cast<std::uint8_t>(*parsed.compare);
  return spec;
}

}  // namespace

void addCheatsRequests(platform::RequestRouter& router, std::shared_ptr<contract::CheatService> service) {
  router.add("cheats", contract::CHEATS_LIST_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseCheatsListParams(params, "params"));
    const auto listing = service->list();
    contract::CheatsListResult result;
    result.available = listing.available;
    result.powered = listing.powered;
    result.enabled = listing.enabled;
    result.limit = static_cast<std::int64_t>(contract::CHEAT_LIMIT);
    for (const auto& entry : listing.cheats) result.cheats.push_back(cheatToWire(entry));
    return nlohmann::json(result);
  });
  router.add("cheats", contract::CHEATS_ADD_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsAddParams(params, "params");
    return nlohmann::json(contract::CheatsAddResult{cheatToWire(service->add(specOf(*service, parsed), parsed.enabled.value_or(true)))});
  });
  router.add("cheats", contract::CHEATS_UPDATE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsUpdateParams(params, "params");
    contract::CheatUpdate change;
    change.enabled = parsed.enabled;
    change.name = parsed.name;
    if (parsed.value.has_value()) change.value = static_cast<std::uint32_t>(*parsed.value);
    if (parsed.width.has_value()) change.width = static_cast<unsigned>(*parsed.width);
    return nlohmann::json(contract::CheatsUpdateResult{cheatToWire(service->update(static_cast<std::uint32_t>(parsed.id), change))});
  });
  router.add("cheats", contract::CHEATS_REMOVE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsRemoveParams(params, "params");
    service->remove(static_cast<std::uint32_t>(parsed.id));
    return nlohmann::json(contract::CheatsRemoveResult{});
  });
  router.add("cheats", contract::CHEATS_CLEAR_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseCheatsClearParams(params, "params"));
    return nlohmann::json(contract::CheatsClearResult{static_cast<std::int64_t>(service->clear())});
  });
  router.add("cheats", contract::CHEATS_DECODE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsDecodeParams(params, "params");
    const auto decoded = service->decode(parsed.code);
    contract::CheatsDecodeResult result;
    result.kind = kindName(decoded.kind);
    result.address = decoded.address;
    result.value = decoded.value;
    result.width = decoded.width;
    if (decoded.compare.has_value()) result.compare = *decoded.compare;
    return nlohmann::json(result);
  });
  router.add("cheats", contract::CHEATS_SEARCH_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsSearchStartParams(params, "params");
    const auto progress = service->searchStart(static_cast<unsigned>(parsed.width.value_or(1)), parsed.isSigned.value_or(false), parseSearchCompare(parsed.compare.value_or("any")), parsed.value);
    return nlohmann::json(contract::CheatsSearchStartResult{searchToWire(progress)});
  });
  router.add("cheats", contract::CHEATS_SEARCH_FILTER_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsSearchFilterParams(params, "params");
    return nlohmann::json(contract::CheatsSearchFilterResult{searchToWire(service->searchFilter(static_cast<std::uint32_t>(parsed.id), parseSearchCompare(parsed.compare), parsed.value))});
  });
  router.add("cheats", contract::CHEATS_SEARCH_LIST_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsSearchListParams(params, "params");
    const auto listing = service->searchList(static_cast<std::uint32_t>(parsed.id), static_cast<std::uint32_t>(parsed.offset.value_or(0)), static_cast<std::uint32_t>(parsed.limit.value_or(100)));
    contract::CheatsSearchListResult result;
    result.search = searchToWire(listing.status);
    for (const auto& match : listing.matches) result.matches.push_back({match.address, match.value, match.previous});
    return nlohmann::json(result);
  });
  router.add("cheats", contract::CHEATS_SEARCH_CLOSE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsSearchCloseParams(params, "params");
    service->searchClose(static_cast<std::uint32_t>(parsed.id));
    return nlohmann::json(contract::CheatsSearchCloseResult{});
  });
  router.add("cheats", contract::CHEATS_IMPORT_FILE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsImportFileParams(params, "params");
    const auto report = service->importFile(parsed.path);
    return nlohmann::json(contract::CheatsImportFileResult{static_cast<std::int64_t>(report.added), static_cast<std::int64_t>(report.skipped)});
  });
  router.add("cheats", contract::CHEATS_EXPORT_FILE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseCheatsExportFileParams(params, "params");
    return nlohmann::json(contract::CheatsExportFileResult{static_cast<std::int64_t>(service->exportFile(parsed.path))});
  });
}

}  // namespace ember::requests::cheats
