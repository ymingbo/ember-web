/*
 * ------------------------------------------------------------------------
 * 名称：local-state-service.cpp
 * 说明：即时存档服务的实现，见 local-state-service.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "logic/states/local-state-service.hpp"

#include <chrono>
#include <functional>
#include <utility>

#include "contracts/output/screenshot-service.hpp"
#include "contracts/runtime/runtime-error.hpp"
#include "contracts/states/generated/states.hpp"
#include "contracts/states/state-error.hpp"
#include "logic/states/state-file-format.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::logic::states {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::states;
namespace rt = contracts::runtime;

namespace {

/** 状态文件的大小上限（字节）。 */
constexpr std::size_t MAX_STATE_FILE_BYTES = 256U * 1024U * 1024U;

/** 运行服务与输出的错误码转成 states 的；其余原样返回。 */
std::string translate(const std::string& code) {
  if (code == rt::ERROR_NO_CARTRIDGE) return std::string(api::ERROR_NO_MACHINE);
  if (code == rt::ERROR_NOT_POWERED) return std::string(api::ERROR_NOT_POWERED);
  if (code == rt::ERROR_STATE_UNSUPPORTED) return std::string(api::ERROR_UNSUPPORTED);
  if (code == rt::ERROR_STATE_INCOMPATIBLE) return std::string(api::ERROR_INCOMPATIBLE);
  if (code == contracts::output::ERROR_INVALID_FILE_NAME) return std::string(api::ERROR_INVALID_FILE_NAME);
  if (code == contracts::output::ERROR_FILE_FAILED) return std::string(api::ERROR_FILE_FAILED);
  if (code == contracts::output::ERROR_FILE_NOT_FOUND) return std::string(api::ERROR_FILE_NOT_FOUND);
  return code;
}

std::uint64_t nowSeconds() { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }

}  // namespace

LocalStateService::LocalStateService(std::shared_ptr<rt::RuntimeService> runtime, std::shared_ptr<api::StateFiles> files, std::shared_ptr<contracts::output::DebugFileWriter> debugFiles, std::shared_ptr<platform::EventSink> events)
    : runtime_(std::move(runtime)), files_(std::move(files)), debugFiles_(std::move(debugFiles)), events_(std::move(events)) {}

void LocalStateService::translateErrors(const std::function<void()>& action) {
  try {
    action();
  } catch (const shared::CoreError& error) {
    const std::string code(error.code());
    const std::string translated = translate(code);
    if (translated == code) throw;
    throw shared::CoreError(translated, error.what());
  }
}

void LocalStateService::checkSlot(int slot) {
  if (slot < 1 || slot > api::SLOT_COUNT) throw shared::SchemaError(trf("槽号必须在 1 到 {SLOT_COUNT} 之间", {{"SLOT_COUNT", api::SLOT_COUNT}}));
}

std::string LocalStateService::identity() const {
  const auto status = runtime_->status();
  if (!status.machine.has_value()) throw shared::CoreError(api::ERROR_NO_MACHINE, tr("还没有装入卡带或整机开机，没有可以存档的机器"));
  return *status.machine + ":" + (status.cartridge.has_value() ? status.cartridge->crc32All : status.romLabel.value_or(""));
}

api::SlotListing LocalStateService::slots() {
  api::SlotListing listing;
  const auto status = runtime_->status();
  listing.supported = status.machine.has_value() && status.power == "on" && status.stateSupported.value_or(false);
  for (int slot = 1; slot <= api::SLOT_COUNT; ++slot) listing.slots.push_back({slot, false, 0, 0});
  if (!status.machine.has_value()) return listing;
  const std::string who = identity();
  for (api::SlotRecord& record : listing.slots) {
    const auto bytes = files_->read(files_->slotPath(who, record.slot), MAX_STATE_FILE_BYTES);
    if (!bytes.has_value()) continue;
    // 槽文件读不出来（格式不对）就当空槽，不报错。
    if (const auto content = decodeStateFile(*bytes); content && content->identity == who) {
      record.used = true;
      record.savedAt = content->savedAt;
      record.frame = content->frame;
    }
  }
  return listing;
}

std::vector<std::uint8_t> LocalStateService::encodeCurrent(std::uint64_t& savedAt, std::uint64_t& frame) {
  StateFileContent content;
  content.identity = identity();
  rt::StateData data;
  translateErrors([&] { data = runtime_->exportState(); });
  content.machine = std::move(data.machine);
  content.frame = data.frame;
  content.region = std::move(data.region);
  content.savedAt = nowSeconds();
  savedAt = content.savedAt;
  frame = content.frame;
  return encodeStateFile(content);
}

api::SlotRecord LocalStateService::saveSlot(int slot) {
  checkSlot(slot);
  api::SlotRecord record{slot, true, 0, 0};
  const auto bytes = encodeCurrent(record.savedAt, record.frame);
  files_->write(files_->slotPath(identity(), slot), bytes);
  events_->publish(api::STATES_SLOTS_CHANGED_EVENT, nlohmann::json::object());
  return record;
}

void LocalStateService::restore(const std::vector<std::uint8_t>& bytes) {
  const auto content = decodeStateFile(bytes);
  if (!content.has_value()) throw shared::CoreError(api::ERROR_INVALID_FILE, tr("这不是即时存档文件，或文件已经损坏"));
  if (content->identity != identity()) throw shared::CoreError(api::ERROR_MISMATCH, tr("这个存档属于另一个机型或卡带，不能读到现在的机器里"));
  translateErrors([&] { runtime_->importState(rt::StateData{content->machine, content->frame, content->region}); });
}

void LocalStateService::loadSlot(int slot) {
  checkSlot(slot);
  const auto bytes = files_->read(files_->slotPath(identity(), slot), MAX_STATE_FILE_BYTES);
  if (!bytes.has_value()) throw shared::CoreError(api::ERROR_SLOT_EMPTY, trf("第 {slot} 号存档槽是空的", {{"slot", slot}}));
  restore(*bytes);
}

void LocalStateService::saveFile(const std::string& path) {
  std::uint64_t savedAt = 0;
  std::uint64_t frame = 0;
  files_->write(path, encodeCurrent(savedAt, frame));
}

void LocalStateService::loadFile(const std::string& path) {
  const auto bytes = files_->read(path, MAX_STATE_FILE_BYTES);
  if (!bytes.has_value()) throw shared::CoreError(api::ERROR_FILE_FAILED, trf("文件不存在：{path}", {{"path", path}}));
  restore(*bytes);
}

api::ExportReport LocalStateService::exportToOutput(const std::string& fileName) {
  translateErrors([&] { debugFiles_->validateName(fileName); });
  std::uint64_t savedAt = 0;
  std::uint64_t frame = 0;
  const auto bytes = encodeCurrent(savedAt, frame);
  api::ExportReport report;
  translateErrors([&] { report.file = debugFiles_->writeBytes(fileName, bytes); });
  report.size = bytes.size();
  return report;
}

void LocalStateService::importFromOutput(const std::string& fileName) {
  std::vector<std::uint8_t> bytes;
  translateErrors([&] {
    debugFiles_->validateName(fileName);
    bytes = debugFiles_->readBytes(fileName, MAX_STATE_FILE_BYTES);
  });
  restore(bytes);
}

}  // namespace ember::logic::states
