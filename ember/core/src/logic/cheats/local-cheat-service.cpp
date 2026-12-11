/*
 * ------------------------------------------------------------------------
 * 名称：local-cheat-service.cpp
 * 说明：金手指服务的实现，见 local-cheat-service.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/cheats/local-cheat-service.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <utility>

#include "contracts/cheats/cheat-error.hpp"
#include "contracts/cheats/generated/cheats.hpp"
#include "contracts/inspector/inspector-error.hpp"
#include "contracts/runtime/runtime-error.hpp"
#include "logic/cheats/cheat-code.hpp"
#include "logic/cheats/cheat-list-text.hpp"
#include "logic/cheats/cheat-rules.hpp"
#include "logic/cheats/ram-ranges.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::logic::cheats {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::cheats;
namespace hw = contracts::hardware;
namespace ins = contracts::inspector;
namespace rt = contracts::runtime;
using shared::search::MemorySearch;

namespace {

/** 搜索与读写金手指用的总线空间：CPU 总线，64 KiB。 */
constexpr const char* kCpuSpace = "cpu";
constexpr std::uint32_t kCpuSize = 0x10000;
/** 地址映射的采样间隔：RAM 与 ROM 的分界都是它的整数倍。 */
constexpr std::uint32_t kMapGranularity = 16;
/** 导入的文件最大字节数。 */
constexpr std::size_t kMaxImportBytes = 1024U * 1024U;

/** 运行与检查器的错误码转成 cheats 的；其余原样返回。 */
std::string translateCode(const std::string& code) {
  if (code == rt::ERROR_NO_CARTRIDGE || code == ins::ERROR_NO_CARTRIDGE) return std::string(api::ERROR_NO_MACHINE);
  if (code == rt::ERROR_NOT_POWERED || code == ins::ERROR_NOT_POWERED) return std::string(api::ERROR_NOT_POWERED);
  if (code == rt::ERROR_DEBUG_UNSUPPORTED || code == ins::ERROR_UNSUPPORTED || code == ins::ERROR_UNKNOWN_SPACE || code == ins::ERROR_OUT_OF_RANGE) return std::string(api::ERROR_UNSUPPORTED);
  return code;
}

/** 执行动作，把运行与检查器的错误码转成 cheats 的。 */
template <typename Action>
auto translated(Action&& action) -> decltype(action()) {
  try {
    return action();
  } catch (const shared::CoreError& error) {
    const std::string code(error.code());
    const std::string mapped = translateCode(code);
    if (mapped == code) throw;
    throw shared::CoreError(mapped, error.what());
  }
}

/** 搜索的参数不合格。 */
[[noreturn]] void invalidSearch(const std::string& reason) { throw shared::CoreError(api::ERROR_INVALID_SEARCH, trf("搜索的参数不合格：{reason}", {{"reason", reason}})); }

/** 把地址写成 $XXXX。 */
std::string hexAddress(unsigned address) {
  char buffer[16];
  std::snprintf(buffer, sizeof buffer, "$%04X", address);
  return buffer;
}

/**
 * 当前运行状态对应的游戏标识：
 * 机型加卡带的 crc32All（整机机型没有卡带时用 ROM 标签），与即时存档同一个写法。
 */
std::string identityOf(const rt::RuntimeStatusResult& status) {
  return *status.machine + ":" + (status.cartridge.has_value() ? status.cartridge->crc32All : status.romLabel.value_or(""));
}

/** 文本是不是以 { 开头（跳过文件头标记与空白），即是不是 JSON 文件。 */
bool looksLikeJson(const std::string& text) {
  std::size_t at = text.starts_with("\xEF\xBB\xBF") ? 3 : 0;
  while (at < text.size() && (text[at] == ' ' || text[at] == '\t' || text[at] == '\r' || text[at] == '\n')) ++at;
  return at < text.size() && text[at] == '{';
}

}  // namespace

LocalCheatService::LocalCheatService(std::shared_ptr<rt::RuntimeService> runtime, std::shared_ptr<ins::InspectorService> inspector, std::shared_ptr<api::CheatStore> store, std::shared_ptr<api::CheatCodec> codec, std::shared_ptr<platform::EventSink> events, bool enabled)
    : runtime_(std::move(runtime)), inspector_(std::move(inspector)), store_(std::move(store)), codec_(std::move(codec)), events_(std::move(events)), enabled_(enabled) {
  runtime_->setMachineHook([this](rt::DebugContext& context) { onMachine(context); });
  runtime_->setFrameHook([this](rt::DebugContext& context) { onFrame(context); });
}

LocalCheatService::~LocalCheatService() {
  try {
    runtime_->setMachineHook({});
    runtime_->setFrameHook({});
  } catch (const shared::CoreError&) {
    // 运行服务已停止，钩子随模拟线程一起结束，没有要取消的。
  }
}

/* ---------------------------------------------------------------- 表与应用 */

std::string LocalCheatService::requireIdentity() const {
  const auto status = runtime_->status();
  if (!status.machine.has_value()) throw shared::CoreError(api::ERROR_NO_MACHINE, tr("还没有装入卡带或整机开机，没有可以放金手指的游戏"));
  return identityOf(status);
}

bool LocalCheatService::loadFor(const std::string& identity) {
  if (identity == identity_) return false;
  identity_ = identity;
  cheats_.clear();
  nextId_ = 1;
  rebuild();
  if (identity.empty()) return true;
  // 读失败时表保持为空，错误交给调用方；同一个游戏不再重读。
  const auto text = store_->loadGame(identity);
  if (!text.has_value()) return true;
  const auto file = codec_->decode(*text);
  if (!file.has_value()) return true;
  for (api::CheatEntry entry : file->cheats) {
    if (cheats_.size() >= api::CHEAT_LIMIT) break;
    normalizeCheatSpec(entry.spec);
    if (checkCheatSpec(entry.spec).has_value()) continue;
    entry.id = nextId_++;
    cheats_.push_back(std::move(entry));
  }
  rebuild();
  return true;
}

void LocalCheatService::rebuild() {
  frozen_.clear();
  patches_.clear();
  if (!enabled_.load()) return;
  for (const api::CheatEntry& entry : cheats_) {
    if (!entry.enabled) continue;
    if (entry.spec.kind == api::CheatKind::Freeze) {
      frozen_.push_back({entry.spec.address, entry.spec.value, entry.spec.width});
    } else {
      patches_.push_back({entry.spec.address, static_cast<std::uint8_t>(entry.spec.value), entry.spec.compare});
    }
  }
}

void LocalCheatService::persist(const std::vector<api::CheatEntry>& list) {
  if (list.empty()) {
    store_->eraseGame(identity_);
  } else {
    store_->saveGame(identity_, codec_->encode(list));
  }
}

void LocalCheatService::checkTargets(const api::CheatSpec& spec) {
  const bool freeze = spec.kind == api::CheatKind::Freeze;
  for (unsigned index = 0; index < spec.width; ++index) {
    const hw::AddressTarget target = translated([&] { return inspector_->resolve(kCpuSpace, spec.address + index); });
    const bool allowed = target.kind == "ram" || (!freeze && target.kind == "rom");
    if (allowed) continue;
    const std::string where = hexAddress(spec.address + index);
    throw shared::CoreError(api::ERROR_INVALID_CHEAT, freeze ? trf("冻结只能用于 RAM 里的地址：{address}", {{"address", where}}) : trf("补丁只能用于 ROM 或 RAM 里的地址：{address}", {{"address", where}}));
  }
  if (freeze) return;
  translated([&] {
    runtime_->inspect([](rt::DebugContext& context) {
      if (context.debugger.extensions() == nullptr) throw shared::CoreError(api::ERROR_UNSUPPORTED, tr("当前的机型不支持补丁类金手指"));
    });
  });
}

void LocalCheatService::writeFrozen(rt::DebugContext& context, const std::vector<Frozen>& frozen) {
  for (const Frozen& item : frozen) {
    std::uint8_t wanted[4];
    std::uint8_t current[4];
    for (unsigned index = 0; index < item.width; ++index) wanted[index] = static_cast<std::uint8_t>(item.value >> (8U * index));
    try {
      context.debugger.readMemory(kCpuSpace, item.address, std::span<std::uint8_t>(current, item.width));
      if (std::equal(wanted, wanted + item.width, current)) continue;
      context.debugger.writeMemory(kCpuSpace, item.address, std::span<const std::uint8_t>(wanted, item.width));
    } catch (const shared::CoreError&) {
      // 这一项写不进去（地址已经不是 RAM 了）就跳过，其余的照常写回。
    }
  }
}

void LocalCheatService::applyPatches(rt::DebugContext& context, const std::vector<hw::ReadPatch>& patches) {
  hw::DebugExtensions* extensions = context.debugger.extensions();
  if (extensions == nullptr) return;
  extensions->setReadPatches(patches);
}

void LocalCheatService::applyNow() {
  std::vector<hw::ReadPatch> patches;
  std::vector<Frozen> frozen;
  {
    std::lock_guard lock(mutex_);
    patches = patches_;
    frozen = frozen_;
  }
  try {
    runtime_->inspect([&](rt::DebugContext& context) {
      applyPatches(context, patches);
      writeFrozen(context, frozen);
    });
  } catch (const shared::CoreError& error) {
    const std::string code(error.code());
    // 没有主机或没有通电时，等下一次装配或上电的钩子再交给主机。
    if (code == rt::ERROR_NO_CARTRIDGE || code == rt::ERROR_NOT_POWERED || code == rt::ERROR_DEBUG_UNSUPPORTED) return;
    throw;
  }
}

void LocalCheatService::publishChanged() { events_->publish(api::CHEATS_CHANGED_EVENT, nlohmann::json::object()); }

void LocalCheatService::onMachine(rt::DebugContext& context) {
  std::vector<hw::ReadPatch> patches;
  bool changed = false;
  bool serialChanged = false;
  std::exception_ptr failure;
  {
    std::lock_guard lock(mutex_);
    try {
      changed = loadFor(context.identity);
    } catch (const shared::CoreError&) {
      changed = true;
      failure = std::current_exception();
    }
    patches = patches_;
    serialChanged = context.machineSerial != serial_;
    serial_ = context.machineSerial;
  }
  if (serialChanged) {
    std::lock_guard lock(searchMutex_);
    searches_.clear();
  }
  applyPatches(context, patches);
  if (changed) publishChanged();
  if (failure) std::rethrow_exception(failure);
}

void LocalCheatService::onFrame(rt::DebugContext& context) {
  if (!enabled_.load()) return;
  bool stale = false;
  {
    std::lock_guard lock(mutex_);
    stale = context.identity != identity_;
  }
  if (stale) onMachine(context);
  std::lock_guard lock(mutex_);
  writeFrozen(context, frozen_);
}

void LocalCheatService::setEnabled(bool enabled) {
  if (enabled_.exchange(enabled) == enabled) return;
  {
    std::lock_guard lock(mutex_);
    rebuild();
  }
  applyNow();
  publishChanged();
}

/* ---------------------------------------------------------------- 表的增删改 */

api::CheatListing LocalCheatService::list() {
  const auto status = runtime_->status();
  api::CheatListing listing;
  listing.enabled = enabled_.load();
  listing.available = status.machine.has_value();
  listing.powered = status.power == "on";
  if (!listing.available) return listing;
  const std::string identity = identityOf(status);
  std::lock_guard lock(mutex_);
  loadFor(identity);
  listing.cheats = cheats_;
  return listing;
}

api::CheatEntry LocalCheatService::add(const api::CheatSpec& requested, bool enabled) {
  const std::string identity = requireIdentity();
  api::CheatSpec spec = requested;
  normalizeCheatSpec(spec);
  if (const auto reason = checkCheatSpec(spec)) throw shared::CoreError(api::ERROR_INVALID_CHEAT, *reason);
  checkTargets(spec);
  api::CheatEntry added;
  {
    std::lock_guard lock(mutex_);
    loadFor(identity);
    if (cheats_.size() >= api::CHEAT_LIMIT) throw shared::CoreError(api::ERROR_CHEAT_LIMIT, trf("金手指最多 {limit} 项，先删掉不用的", {{"limit", api::CHEAT_LIMIT}}));
    added = {nextId_, std::move(spec), enabled};
    auto next = cheats_;
    next.push_back(added);
    persist(next);
    cheats_ = std::move(next);
    ++nextId_;
    rebuild();
  }
  applyNow();
  publishChanged();
  return added;
}

api::CheatEntry LocalCheatService::update(std::uint32_t id, const api::CheatUpdate& change) {
  const std::string identity = requireIdentity();
  const auto find = [id](std::vector<api::CheatEntry>& list) {
    const auto found = std::find_if(list.begin(), list.end(), [id](const api::CheatEntry& entry) { return entry.id == id; });
    if (found == list.end()) throw shared::CoreError(api::ERROR_NO_CHEAT, trf("没有编号为 {id} 的金手指", {{"id", id}}));
    return found;
  };
  api::CheatEntry candidate;
  {
    std::lock_guard lock(mutex_);
    loadFor(identity);
    candidate = *find(cheats_);
  }
  const unsigned oldWidth = candidate.spec.width;
  if (change.enabled.has_value()) candidate.enabled = *change.enabled;
  if (change.name.has_value()) candidate.spec.name = std::string(limitCheatName(*change.name));
  if (change.value.has_value() || change.width.has_value()) {
    if (candidate.spec.kind != api::CheatKind::Freeze) throw shared::CoreError(api::ERROR_INVALID_CHEAT, tr("只有冻结的值与字节数可以修改"));
    if (change.value.has_value()) candidate.spec.value = *change.value;
    if (change.width.has_value()) candidate.spec.width = *change.width;
    if (const auto reason = checkCheatSpec(candidate.spec)) throw shared::CoreError(api::ERROR_INVALID_CHEAT, *reason);
    if (candidate.spec.width > oldWidth) checkTargets(candidate.spec);
  }
  {
    std::lock_guard lock(mutex_);
    auto next = cheats_;
    *find(next) = candidate;
    persist(next);
    cheats_ = std::move(next);
    rebuild();
  }
  applyNow();
  publishChanged();
  return candidate;
}

void LocalCheatService::remove(std::uint32_t id) {
  const std::string identity = requireIdentity();
  {
    std::lock_guard lock(mutex_);
    loadFor(identity);
    auto next = cheats_;
    const auto found = std::find_if(next.begin(), next.end(), [id](const api::CheatEntry& entry) { return entry.id == id; });
    if (found == next.end()) throw shared::CoreError(api::ERROR_NO_CHEAT, trf("没有编号为 {id} 的金手指", {{"id", id}}));
    next.erase(found);
    persist(next);
    cheats_ = std::move(next);
    rebuild();
  }
  applyNow();
  publishChanged();
}

std::size_t LocalCheatService::clear() {
  const std::string identity = requireIdentity();
  std::size_t removed = 0;
  {
    std::lock_guard lock(mutex_);
    loadFor(identity);
    removed = cheats_.size();
    if (removed == 0) return 0;
    persist({});
    cheats_.clear();
    rebuild();
  }
  applyNow();
  publishChanged();
  return removed;
}

api::DecodedCheatCode LocalCheatService::decode(const std::string& code) {
  const auto decoded = parseCheatCode(code);
  if (!decoded.has_value()) throw shared::CoreError(api::ERROR_INVALID_CODE, tr("不是合格的金手指码：可以是 6 或 8 个字母的 Game Genie 码，或写成 AAAA:VV、AAAA?CC:VV"));
  return *decoded;
}

/* ---------------------------------------------------------------- 导入与导出 */

api::ImportReport LocalCheatService::importFile(const std::string& path) {
  const std::string identity = requireIdentity();
  const std::string text = store_->readFile(path, kMaxImportBytes);
  std::vector<api::CheatEntry> incoming;
  std::size_t skipped = 0;
  if (looksLikeJson(text)) {
    auto file = codec_->decode(text);
    if (!file.has_value()) throw shared::CoreError(api::ERROR_INVALID_FILE, tr("这不是金手指文件，或文件已经损坏"));
    incoming = std::move(file->cheats);
    skipped = file->skipped;
    if (incoming.empty() && skipped > 0) throw shared::CoreError(api::ERROR_INVALID_FILE, tr("文件里没有可用的金手指"));
  } else {
    const ParsedCheatList parsed = parseCheatList(text);
    skipped = parsed.invalid;
    for (const api::CheatSpec& spec : parsed.specs) incoming.push_back({0, spec, true});
    if (incoming.empty()) throw shared::CoreError(api::ERROR_INVALID_FILE, tr("文件里没有可用的金手指"));
  }

  api::ImportReport report;
  {
    std::lock_guard lock(mutex_);
    loadFor(identity);
    auto next = cheats_;
    std::uint32_t id = nextId_;
    for (api::CheatEntry& entry : incoming) {
      normalizeCheatSpec(entry.spec);
      const bool duplicate = std::any_of(next.begin(), next.end(), [&entry](const api::CheatEntry& have) { return sameCheat(have.spec, entry.spec); });
      if (duplicate || next.size() >= api::CHEAT_LIMIT || checkCheatSpec(entry.spec).has_value()) {
        ++skipped;
        continue;
      }
      entry.id = id++;
      next.push_back(std::move(entry));
      ++report.added;
    }
    report.skipped = skipped;
    if (report.added > 0) {
      persist(next);
      cheats_ = std::move(next);
      nextId_ = id;
      rebuild();
    }
  }
  if (report.added > 0) {
    applyNow();
    publishChanged();
  }
  return report;
}

std::size_t LocalCheatService::exportFile(const std::string& path) {
  const std::string identity = requireIdentity();
  std::vector<api::CheatEntry> copy;
  {
    std::lock_guard lock(mutex_);
    loadFor(identity);
    copy = cheats_;
  }
  store_->writeFile(path, codec_->encode(copy));
  return copy.size();
}

/* ---------------------------------------------------------------- 内存搜索 */

api::SearchProgress LocalCheatService::searchStart(unsigned width, bool isSigned, api::SearchCompare compare, std::optional<std::int64_t> value) {
  shared::search::SearchOptions options;
  options.space = kCpuSpace;
  options.address = 0;
  options.length = kCpuSize;
  options.width = width;
  options.isSigned = isSigned;
  try {
    MemorySearch::validate(options);
    if (MemorySearch::comparesWithPrevious(compare)) invalidSearch(tr("第一次搜索只能与给定的值比较"));
    {
      std::lock_guard lock(searchMutex_);
      if (searches_.size() >= api::SEARCH_LIMIT) throw shared::CoreError(api::ERROR_SEARCH_LIMIT, trf("同时进行的搜索最多 {limit} 个，先结束不用的", {{"limit", api::SEARCH_LIMIT}}));
    }
    const auto ranges = uniqueRamRanges(translated([&] { return inspector_->memoryMap(kCpuSpace, 0, kCpuSize, kMapGranularity); }));
    auto snapshot = translated([&] { return inspector_->readMemory(kCpuSpace, 0, kCpuSize); });
    std::lock_guard lock(searchMutex_);
    if (searches_.size() >= api::SEARCH_LIMIT) throw shared::CoreError(api::ERROR_SEARCH_LIMIT, trf("同时进行的搜索最多 {limit} 个，先结束不用的", {{"limit", api::SEARCH_LIMIT}}));
    const std::uint32_t id = nextSearchId_;
    MemorySearch search(id, options, snapshot);
    search.restrictTo(ranges);
    if (compare != api::SearchCompare::Any) search.filter(compare, value, std::move(snapshot));
    ++nextSearchId_;
    return searches_.emplace(id, std::move(search)).first->second.status();
  } catch (const shared::search::SearchError& error) {
    invalidSearch(error.what());
  }
}

api::SearchProgress LocalCheatService::searchFilter(std::uint32_t id, api::SearchCompare compare, std::optional<std::int64_t> value) {
  const auto missing = [id] { return shared::CoreError(api::ERROR_NO_SEARCH, trf("没有编号为 {id} 的搜索", {{"id", id}})); };
  {
    std::lock_guard lock(searchMutex_);
    if (searches_.find(id) == searches_.end()) throw missing();
  }
  auto snapshot = translated([&] { return inspector_->readMemory(kCpuSpace, 0, kCpuSize); });
  std::lock_guard lock(searchMutex_);
  const auto found = searches_.find(id);
  if (found == searches_.end()) throw missing();
  try {
    found->second.filter(compare, value, std::move(snapshot));
  } catch (const shared::search::SearchError& error) {
    invalidSearch(error.what());
  }
  return found->second.status();
}

api::SearchListing LocalCheatService::searchList(std::uint32_t id, std::uint32_t offset, std::uint32_t limit) {
  std::lock_guard lock(searchMutex_);
  const auto found = searches_.find(id);
  if (found == searches_.end()) throw shared::CoreError(api::ERROR_NO_SEARCH, trf("没有编号为 {id} 的搜索", {{"id", id}}));
  return {found->second.status(), found->second.list(offset, limit)};
}

void LocalCheatService::searchClose(std::uint32_t id) {
  std::lock_guard lock(searchMutex_);
  if (searches_.erase(id) == 0) throw shared::CoreError(api::ERROR_NO_SEARCH, trf("没有编号为 {id} 的搜索", {{"id", id}}));
}

}  // namespace ember::logic::cheats
