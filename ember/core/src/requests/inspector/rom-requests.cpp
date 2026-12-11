/*
 * ------------------------------------------------------------------------
 * 名称：rom-requests.cpp
 * 说明：inspector 模块里 ROM 改写请求的登记实现：校验参数，调用 ROM 改写服务，返回结果。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "requests/inspector/rom-requests.hpp"

#include <utility>

#include "contracts/inspector/generated/inspector.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::requests::inspector {

namespace contract = ::ember::contracts::inspector;

namespace {

/** 反汇编时每个 bank 的默认起始 CPU 地址，与 Schema 里的说明一致。 */
constexpr std::int64_t DEFAULT_ORG = 0x8000;

contract::RomInfo romWire(const contract::RomReport& report) {
  contract::RomInfo wire;
  for (const contract::RomStorageReport& item : report.storages) {
    wire.storages.push_back(contract::RomStorage{item.space, item.section, static_cast<std::int64_t>(item.size), static_cast<std::int64_t>(item.changed)});
  }
  wire.changed = static_cast<std::int64_t>(report.changed);
  if (report.written != 0) wire.written = static_cast<std::int64_t>(report.written);
  if (!report.file.empty()) {
    wire.file = report.file;
    wire.fileSize = static_cast<std::int64_t>(report.fileSize);
  }
  return wire;
}

}  // namespace

void addRomRequests(platform::RequestRouter& router, std::shared_ptr<contract::RomService> service) {
  router.add("inspector", contract::INSPECTOR_ROM_STATUS_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorRomStatusParams(params, "params"));
    return nlohmann::json(contract::InspectorRomStatusResult{romWire(service->status())});
  });
  router.add("inspector", contract::INSPECTOR_ROM_WRITE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorRomWriteParams(params, "params");
    const auto address = static_cast<std::uint32_t>(parsed.address.value_or(0));
    if (parsed.bytes.has_value() == parsed.file.has_value()) throw shared::SchemaError("bytes 与 file 要给一个，不能都给或都不给");
    if (parsed.file.has_value()) return nlohmann::json(contract::InspectorRomWriteResult{romWire(service->writeFile(parsed.space, address, *parsed.file))});
    std::vector<std::uint8_t> bytes;
    bytes.reserve(parsed.bytes->size());
    for (const std::int64_t value : *parsed.bytes) bytes.push_back(static_cast<std::uint8_t>(value));
    return nlohmann::json(contract::InspectorRomWriteResult{romWire(service->write(parsed.space, address, bytes))});
  });
  router.add("inspector", contract::INSPECTOR_ROM_REVERT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorRomRevertParams(params, "params");
    return nlohmann::json(contract::InspectorRomRevertResult{romWire(service->revert(parsed.space))});
  });
  router.add("inspector", contract::INSPECTOR_ROM_SAVE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorRomSaveParams(params, "params");
    return nlohmann::json(contract::InspectorRomSaveResult{romWire(service->saveNes(parsed.file))});
  });
  router.add("inspector", contract::INSPECTOR_ROM_PATCH_CREATE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorRomPatchCreateParams(params, "params");
    return nlohmann::json(contract::InspectorRomPatchCreateResult{romWire(service->createPatch(parsed.file, parsed.format.value_or("ips")))});
  });
  router.add("inspector", contract::INSPECTOR_ROM_PATCH_APPLY_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorRomPatchApplyParams(params, "params");
    return nlohmann::json(contract::InspectorRomPatchApplyResult{romWire(service->applyPatch(parsed.file))});
  });
  router.add("inspector", contract::INSPECTOR_ROM_DISASSEMBLE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorRomDisassembleParams(params, "params");
    std::optional<std::uint32_t> lastBankOrg;
    if (parsed.lastBankOrg.has_value()) lastBankOrg = static_cast<std::uint32_t>(*parsed.lastBankOrg);
    const auto report = service->disassemble(parsed.file, parsed.cdl.value_or(""), static_cast<std::uint32_t>(parsed.org.value_or(DEFAULT_ORG)), static_cast<std::uint32_t>(parsed.bankSize.value_or(0)), lastBankOrg);
    return nlohmann::json(contract::InspectorRomDisassembleResult{report.file, static_cast<std::int64_t>(report.banks), static_cast<std::int64_t>(report.codeBytes), static_cast<std::int64_t>(report.dataBytes),
                                                                 static_cast<std::int64_t>(report.labels), static_cast<std::int64_t>(report.lines)});
  });
}

}  // namespace ember::requests::inspector
