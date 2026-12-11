/*
 * ------------------------------------------------------------------------
 * 名称：local-inspector-service.cpp
 * 说明：检查器服务的实现，见 local-inspector-service.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/local-inspector-service.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "contracts/hardware/hardware-error.hpp"
#include "contracts/inspector/generated/inspector.hpp"
#include "contracts/inspector/inspector-error.hpp"
#include "contracts/output/screenshot-service.hpp"
#include "contracts/runtime/runtime-error.hpp"
#include "logic/inspector/ppu-view.hpp"
#include "logic/inspector/wav-file.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::inspector {

namespace api = contracts::inspector;
namespace hw = contracts::hardware;
namespace rt = contracts::runtime;
using shared::search::MemorySearch;

namespace {

/** 卡带存储区空间的前缀。 */
constexpr std::string_view CART_PREFIX = "cart.";

/** 运行与硬件的错误码转成 inspector 的；其余原样返回。 */
std::string translate(const std::string& code) {
  if (code == rt::ERROR_NO_CARTRIDGE) return std::string(api::ERROR_NO_CARTRIDGE);
  if (code == rt::ERROR_NOT_POWERED) return std::string(api::ERROR_NOT_POWERED);
  if (code == rt::ERROR_DEBUG_UNSUPPORTED) return std::string(api::ERROR_UNSUPPORTED);
  if (code == hw::ERROR_UNKNOWN_SPACE) return std::string(api::ERROR_UNKNOWN_SPACE);
  if (code == hw::ERROR_SPACE_OUT_OF_RANGE || code == hw::ERROR_STORAGE_OUT_OF_RANGE) return std::string(api::ERROR_OUT_OF_RANGE);
  if (code == hw::ERROR_SPACE_READ_ONLY) return std::string(api::ERROR_READ_ONLY);
  if (code == hw::ERROR_INVALID_STATE) return std::string(api::ERROR_INVALID_STATE);
  if (code == hw::ERROR_INVALID_BREAKPOINT) return std::string(api::ERROR_INVALID_BREAKPOINT);
  if (code == hw::ERROR_BREAKPOINT_LIMIT) return std::string(api::ERROR_BREAKPOINT_LIMIT);
  if (code == hw::ERROR_INVALID_CONDITION) return std::string(api::ERROR_INVALID_CONDITION);
  if (code == hw::ERROR_RECORDER_LIMIT) return std::string(api::ERROR_RECORDING_LIMIT);
  if (code == hw::ERROR_NO_RECORDER) return std::string(api::ERROR_NO_RECORDING);
  if (code == hw::ERROR_CDL_ACTIVE) return std::string(api::ERROR_CDL_ACTIVE);
  if (code == contracts::output::ERROR_INVALID_FILE_NAME) return std::string(api::ERROR_INVALID_FILE_NAME);
  if (code == contracts::output::ERROR_FILE_FAILED) return std::string(api::ERROR_FILE_FAILED);
  if (code == contracts::output::ERROR_FILE_NOT_FOUND) return std::string(api::ERROR_FILE_NOT_FOUND);
  return code;
}

/** 卡带存储区空间的存储区标识；不是 cart. 开头时返回空。 */
std::optional<std::string> cartStorageId(const std::string& space) {
  if (!space.starts_with(CART_PREFIX)) return std::nullopt;
  return space.substr(CART_PREFIX.size());
}

/** 按空间标识取卡带的存储区；没有时抛出 inspector.unknownSpace。 */
const hw::StorageRegion& cartStorage(rt::DebugContext& context, const std::string& id, const std::string& space) {
  const hw::StorageRegion* region = context.cartridge == nullptr ? nullptr : context.cartridge->storage(id);
  if (region == nullptr) throw shared::CoreError(hw::ERROR_UNKNOWN_SPACE, "没有这个内存空间：" + space);
  return *region;
}

void checkRange(const std::string& space, std::size_t size, std::uint32_t address, std::size_t length) {
  if (address > size || length > size - address) {
    throw shared::CoreError(hw::ERROR_SPACE_OUT_OF_RANGE, "空间 " + space + " 的大小是 " + std::to_string(size) + " 字节，访问 " + std::to_string(address) + " 起的 " + std::to_string(length) + " 字节超出范围");
  }
}

/** 卡带脚本状态。 */
api::StateReport mapperState(const contracts::mappers::MapperCartridge& cartridge) {
  api::StateReport state{"mapper", false, {}};
  for (const std::string& name : cartridge.stateNames()) state.fields.push_back({name, static_cast<std::int64_t>(cartridge.state(name).value_or(0)), "卡带脚本的内部状态（只读）"});
  return state;
}

/** 各模块的状态；module 不为空时只取这一个，没有这个模块时抛出 hardware.invalidState。 */
std::vector<api::StateReport> collectStates(rt::DebugContext& context, const std::optional<std::string>& module) {
  std::vector<api::StateReport> states;
  for (const std::string& name : context.debugger.stateModules()) {
    if (module.has_value() && *module != name) continue;
    states.push_back({name, name == "cpu", context.debugger.readState(name)});
  }
  if (context.cartridge != nullptr && (!module.has_value() || *module == "mapper")) states.push_back(mapperState(*context.cartridge));
  if (module.has_value() && states.empty()) throw shared::CoreError(hw::ERROR_INVALID_STATE, "没有这个状态模块：" + *module);
  return states;
}

/** 标记的统计。 */
api::CdlReport cdlStatistics(const std::vector<std::uint8_t>& flags) {
  api::CdlReport report;
  report.size = flags.size();
  for (const std::uint8_t flag : flags) {
    if ((flag & hw::CDL_CODE) != 0) ++report.codeBytes;
    if ((flag & hw::CDL_DATA) != 0) ++report.dataBytes;
  }
  return report;
}

}  // namespace

LocalInspectorService::LocalInspectorService(std::shared_ptr<rt::RuntimeService> runtime, std::shared_ptr<platform::EventSink> events, std::shared_ptr<contracts::output::DebugFileWriter> files, std::shared_ptr<api::MovieCodec> movieCodec)
    : runtime_(std::move(runtime)), events_(std::move(events)), files_(std::move(files)), movieCodec_(std::move(movieCodec)) {
  runtime_->setObserver([this](rt::DebugContext& context) {
    if (watcher_.list().empty()) return;
    const auto cycles = static_cast<std::int64_t>(context.machine.cpuRegisters().cycles);
    for (const auto& change : watcher_.observe(context)) {
      events_->publish(api::INSPECTOR_STATE_CHANGED_EVENT, nlohmann::json(api::InspectorStateChangedData{change.path, change.oldValue, change.newValue, cycles}));
    }
  });
}

LocalInspectorService::~LocalInspectorService() {
  try {
    runtime_->setObserver({});
  } catch (const shared::CoreError&) {
    // 运行服务已停止，观察者随模拟线程一起结束，没有要取消的。
  }
}

void LocalInspectorService::translateErrors(const std::function<void()>& action) {
  try {
    action();
  } catch (const shared::CoreError& error) {
    const std::string code(error.code());
    const std::string translated = translate(code);
    if (translated == code) throw;
    throw shared::CoreError(translated, error.what());
  }
}

void LocalInspectorService::inspect(const std::function<void(rt::DebugContext&)>& action) {
  translateErrors([&] { runtime_->inspect(action); });
}

std::vector<hw::MemorySpace> LocalInspectorService::listSpaces() {
  std::vector<hw::MemorySpace> spaces;
  inspect([&](rt::DebugContext& context) {
    spaces = context.debugger.memorySpaces();
    if (context.cartridge == nullptr) return;
    for (const auto& item : context.cartridge->storageList()) {
      const bool ram = item.kind == hw::StorageKind::Ram;
      spaces.push_back({std::string(CART_PREFIX) + item.id, std::string("卡带的存储区 ") + item.id + (ram ? "（RAM）" : "（ROM，不能写）"), item.size, ram});
    }
  });
  return spaces;
}

std::vector<std::uint8_t> LocalInspectorService::readMemory(const std::string& space, std::uint32_t address, std::uint32_t length) {
  std::vector<std::uint8_t> bytes(length);
  inspect([&](rt::DebugContext& context) {
    if (const auto id = cartStorageId(space)) {
      const hw::StorageRegion& region = cartStorage(context, *id, space);
      checkRange(space, region.size(), address, length);
      region.readBlock(address, bytes);
    } else {
      context.debugger.readMemory(space, address, bytes);
    }
  });
  return bytes;
}

std::size_t LocalInspectorService::writeMemory(const std::string& space, std::uint32_t address, std::span<const std::uint8_t> bytes) {
  inspect([&](rt::DebugContext& context) {
    if (const auto id = cartStorageId(space)) {
      const hw::StorageRegion& region = cartStorage(context, *id, space);
      checkRange(space, region.size(), address, bytes.size());
      if (region.kind() == hw::StorageKind::Rom) throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "空间 " + space + " 是 ROM，不能写入");
      for (std::size_t index = 0; index < bytes.size(); ++index) context.cartridge->pokeStorage(*id, address + index, bytes[index]);
    } else {
      context.debugger.writeMemory(space, address, bytes);
    }
  });
  return bytes.size();
}

namespace {

/** 解析总线地址：主机给出“由卡带响应”的地址时，按卡带当前的窗口映射再解析一次。 */
hw::AddressTarget resolveTarget(rt::DebugContext& context, const std::string& space, std::uint32_t address) {
  hw::AddressTarget info = context.debugger.resolve(space, address);
  if (info.kind != "cartridge") return info;
  if (context.cartridge == nullptr) return {"none", "", 0, "没有插卡带，没有设备响应"};
  using Kind = contracts::mappers::AddressInfo::Kind;
  const auto described = context.cartridge->describeAddress(space == "ppu", static_cast<std::uint16_t>(address));
  switch (described.kind) {
    case Kind::Storage: {
      if (!described.mapped) return {"none", "", 0, "卡带的窗口当前没有映射，没有设备响应"};
      const hw::StorageRegion* region = context.cartridge->storage(described.storage);
      const bool ram = region != nullptr && region->kind() == hw::StorageKind::Ram;
      return {ram ? "ram" : "rom", std::string(CART_PREFIX) + described.storage, described.offset, std::string("卡带的存储区 ") + described.storage + "，经窗口映射"};
    }
    case Kind::Register:
      return {"register", "cart.mapper", 0, "mapper 脚本的寄存器，读写都会回调脚本"};
    case Kind::Nametable:
      return {"ram", "cart.nametable", described.offset, "卡带自带的名称表显存（四屏）"};
    case Kind::None:
      break;
  }
  return {"none", "", 0, "卡带不响应这个地址，读到总线上最近的值"};
}

}  // namespace

hw::AddressTarget LocalInspectorService::resolve(const std::string& space, std::uint32_t address) {
  hw::AddressTarget info;
  inspect([&](rt::DebugContext& context) { info = resolveTarget(context, space, address); });
  return info;
}

std::vector<api::StateReport> LocalInspectorService::getState(const std::optional<std::string>& module) {
  std::vector<api::StateReport> states;
  inspect([&](rt::DebugContext& context) { states = collectStates(context, module); });
  return states;
}

api::SnapshotReport LocalInspectorService::snapshot(const std::optional<std::string>& module) {
  api::SnapshotReport report;
  inspect([&](rt::DebugContext& context) {
    report.cycles = context.machine.cpuRegisters().cycles;
    report.states = collectStates(context, module);
    report.breakpoints = context.debugger.breakpoints();
    report.watches = watcher_.list();
  });
  return report;
}

api::WatchEntry LocalInspectorService::watch(const std::string& path) {
  api::WatchEntry entry;
  inspect([&](rt::DebugContext& context) { entry = watcher_.add(context, path); });
  return entry;
}

void LocalInspectorService::unwatch(const std::string& path) {
  inspect([&](rt::DebugContext&) { watcher_.remove(path); });
}

api::StateReport LocalInspectorService::setState(const std::string& module, std::span<const hw::StateField> fields) {
  api::StateReport state;
  inspect([&](rt::DebugContext& context) {
    if (module == "mapper") throw shared::CoreError(hw::ERROR_SPACE_READ_ONLY, "mapper 的状态只读");
    context.debugger.writeState(module, fields);
    state = {module, module == "cpu", context.debugger.readState(module)};
  });
  return state;
}

std::vector<hw::DisassembledInstruction> LocalInspectorService::disassemble(std::uint16_t address, std::uint32_t count) {
  std::vector<hw::DisassembledInstruction> list;
  inspect([&](rt::DebugContext& context) { list = context.debugger.disassemble(address, count); });
  return list;
}

api::CdlReport LocalInspectorService::startCdl() {
  api::CdlReport report;
  inspect([&](rt::DebugContext& context) {
    contracts::mappers::MapperCartridge* cartridge = context.cartridge;
    const hw::StorageRegion* prg = cartridge == nullptr ? nullptr : cartridge->storage("prg");
    if (prg == nullptr) throw shared::CoreError(api::ERROR_UNSUPPORTED, "卡带没有 PRG-ROM 存储区，无法做代码与数据标记");
    // 换算按调用时的分页，标记的是物理位置；只标 PRG-ROM 里的字节。
    context.debugger.startCdl(prg->size(), [cartridge](std::uint16_t address) -> std::optional<std::size_t> {
      const auto described = cartridge->describeAddress(false, address);
      if (described.kind != contracts::mappers::AddressInfo::Kind::Storage || !described.mapped || described.storage != "prg") return std::nullopt;
      return described.offset;
    });
    report.size = prg->size();
  });
  return report;
}

api::CdlReport LocalInspectorService::stopCdl() {
  api::CdlReport report;
  inspect([&](rt::DebugContext& context) {
    const auto flags = context.debugger.cdlFlags();
    if (!flags.has_value()) throw shared::CoreError(api::ERROR_NO_CDL, "还没有记录过代码与数据标记");
    context.debugger.stopCdl();
    report = cdlStatistics(*flags);
  });
  return report;
}

api::CdlReport LocalInspectorService::saveCdl(const std::string& fileName) {
  const std::string name = fileName.empty() ? "prg.cdl" : fileName;
  translateErrors([&] { files_->validateName(name); });
  std::vector<std::uint8_t> flags;
  inspect([&](rt::DebugContext& context) {
    auto current = context.debugger.cdlFlags();
    if (!current.has_value()) throw shared::CoreError(api::ERROR_NO_CDL, "还没有记录过代码与数据标记");
    flags = std::move(*current);
  });
  api::CdlReport report = cdlStatistics(flags);
  translateErrors([&] { report.file = files_->writeBytes(name, flags); });
  return report;
}

std::uint32_t LocalInspectorService::startRecording(const hw::RecorderSpec& spec, const std::string& fileName) {
  if (!fileName.empty()) translateErrors([&] { files_->validateName(fileName); });
  std::uint32_t id = 0;
  inspect([&](rt::DebugContext& context) { id = context.debugger.startRecorder(spec); });
  const bool callLog = spec.kind == hw::RecorderKind::Call;
  Recording recording{fileName.empty() ? std::string(callLog ? "calllog-" : "trace-") + std::to_string(id) + ".txt" : fileName, callLog};
  std::lock_guard lock(recordingsMutex_);
  recordings_[id] = std::move(recording);
  return id;
}

api::RecordingReport LocalInspectorService::stopRecording(std::uint32_t id, bool callLog) {
  Recording recording;
  {
    std::lock_guard lock(recordingsMutex_);
    const auto found = recordings_.find(id);
    if (found == recordings_.end() || found->second.callLog != callLog) throw shared::CoreError(api::ERROR_NO_RECORDING, "没有编号为 " + std::to_string(id) + " 的" + (callLog ? "调用记录" : "跟踪"));
    recording = found->second;
  }
  hw::RecorderOutput output;
  try {
    inspect([&](rt::DebugContext& context) { output = context.debugger.stopRecorder(id); });
  } catch (const shared::CoreError& error) {
    // 换了卡带，主机上已经没有这项记录。
    if (error.code() == api::ERROR_NO_RECORDING) {
      std::lock_guard lock(recordingsMutex_);
      recordings_.erase(id);
    }
    throw;
  }
  {
    std::lock_guard lock(recordingsMutex_);
    recordings_.erase(id);
  }
  api::RecordingReport report;
  translateErrors([&] { report.file = files_->writeLines(recording.fileName, output.lines); });
  report.lines = output.lines.size();
  report.truncated = output.truncated;
  return report;
}

hw::Breakpoint LocalInspectorService::addBreakpoint(hw::BreakpointKind kind, std::uint16_t first, std::uint16_t last, const std::string& condition) {
  hw::Breakpoint added;
  inspect([&](rt::DebugContext& context) { added = context.debugger.addBreakpoint(kind, first, last, condition); });
  return added;
}

hw::Breakpoint LocalInspectorService::updateBreakpoint(std::uint32_t id, std::optional<bool> enabled, const std::optional<std::string>& condition) {
  hw::Breakpoint updated;
  inspect([&](rt::DebugContext& context) {
    const auto result = context.debugger.updateBreakpoint(id, enabled, condition);
    if (!result.has_value()) throw shared::CoreError(api::ERROR_NO_BREAKPOINT, "没有编号为 " + std::to_string(id) + " 的断点");
    updated = *result;
  });
  return updated;
}

std::vector<hw::Breakpoint> LocalInspectorService::listBreakpoints() {
  std::vector<hw::Breakpoint> list;
  inspect([&](rt::DebugContext& context) { list = context.debugger.breakpoints(); });
  return list;
}

void LocalInspectorService::removeBreakpoint(std::uint32_t id) {
  inspect([&](rt::DebugContext& context) {
    if (!context.debugger.removeBreakpoint(id)) throw shared::CoreError(api::ERROR_NO_BREAKPOINT, "没有编号为 " + std::to_string(id) + " 的断点");
  });
}

std::size_t LocalInspectorService::clearBreakpoints() {
  std::size_t removed = 0;
  inspect([&](rt::DebugContext& context) { removed = context.debugger.clearBreakpoints(); });
  return removed;
}

hw::RecorderSlice LocalInspectorService::readRecording(std::uint32_t id, std::uint64_t from, std::uint32_t maxLines) {
  hw::RecorderSlice slice;
  inspect([&](rt::DebugContext& context) { slice = context.debugger.readRecorder(id, from, maxLines); });
  return slice;
}

std::vector<hw::CallFrame> LocalInspectorService::callStack() {
  std::vector<hw::CallFrame> frames;
  inspect([&](rt::DebugContext& context) { frames = context.debugger.callStack(); });
  return frames;
}

void LocalInspectorService::startProfiler() {
  inspect([&](rt::DebugContext& context) { context.debugger.startProfiler(); });
}

hw::ProfileReport LocalInspectorService::stopProfiler() {
  hw::ProfileReport report;
  inspect([&](rt::DebugContext& context) {
    if (!context.debugger.profile().has_value()) throw shared::CoreError(api::ERROR_NO_PROFILE, "还没有开始过子程序统计");
    context.debugger.stopProfiler();
    report = *context.debugger.profile();
  });
  return report;
}

hw::ProfileReport LocalInspectorService::profile() {
  hw::ProfileReport report;
  inspect([&](rt::DebugContext& context) {
    auto current = context.debugger.profile();
    if (!current.has_value()) throw shared::CoreError(api::ERROR_NO_PROFILE, "还没有开始过子程序统计");
    report = std::move(*current);
  });
  return report;
}

void LocalInspectorService::startEventLog(std::uint32_t maxEvents) {
  inspect([&](rt::DebugContext& context) { context.debugger.startEventLog(maxEvents); });
}

void LocalInspectorService::stopEventLog() {
  inspect([&](rt::DebugContext& context) {
    if (!context.debugger.eventLog(std::nullopt, 1).has_value()) throw shared::CoreError(api::ERROR_NO_EVENT_LOG, "还没有开始过事件记录");
    context.debugger.stopEventLog();
  });
}

hw::EventLogOutput LocalInspectorService::eventLog(std::optional<std::uint64_t> fromFrame, std::uint32_t maxEvents) {
  hw::EventLogOutput output;
  inspect([&](rt::DebugContext& context) {
    auto current = context.debugger.eventLog(fromFrame, maxEvents);
    if (!current.has_value()) throw shared::CoreError(api::ERROR_NO_EVENT_LOG, "还没有开始过事件记录");
    output = std::move(*current);
  });
  return output;
}

std::vector<std::uint8_t> LocalInspectorService::palette() {
  std::vector<std::uint8_t> bytes;
  inspect([&](rt::DebugContext& context) {
    for (const std::uint32_t color : context.debugger.colorTable()) {
      bytes.push_back(static_cast<std::uint8_t>(color & 0xFFU));
      bytes.push_back(static_cast<std::uint8_t>((color >> 8) & 0xFFU));
      bytes.push_back(static_cast<std::uint8_t>((color >> 16) & 0xFFU));
      bytes.push_back(static_cast<std::uint8_t>((color >> 24) & 0xFFU));
    }
  });
  return bytes;
}

namespace {

/** 搜索、查找、转储一次能覆盖的字节数上限。 */
constexpr std::uint32_t MAX_SCAN_BYTES = 16U * 1024U * 1024U;
/** 录像文件的字节数上限。 */
constexpr std::size_t MAX_MOVIE_FILE_BYTES = 256U * 1024U * 1024U;
/** 同时进行的搜索的上限。 */
constexpr std::size_t MAX_SEARCHES = 8;

[[noreturn]] void invalidSearch(const std::string& message) { throw shared::CoreError(api::ERROR_INVALID_SEARCH, message); }

/** 取主机的调试扩展；主机不支持时抛出 inspector.unsupported。 */
hw::DebugExtensions& extensionsOf(rt::DebugContext& context) {
  hw::DebugExtensions* extensions = context.debugger.extensions();
  if (extensions == nullptr) throw shared::CoreError(api::ERROR_UNSUPPORTED, "当前主机型号不支持这项调试功能");
  return *extensions;
}

/** 取主机的声音调试接口；没有时抛出 inspector.unsupported。 */
hw::AudioDebugPort& audioPortOf(rt::DebugContext& context) {
  hw::DebugExtensions* extensions = context.debugger.extensions();
  hw::AudioDebugPort* port = extensions == nullptr ? nullptr : extensions->audioPort();
  if (port == nullptr) throw shared::CoreError(api::ERROR_UNSUPPORTED, "当前主机没有可调试的声音芯片");
  return *port;
}

/** 空间的大小；没有这个空间时抛出 inspector.unknownSpace。 */
std::size_t spaceSize(const std::vector<hw::MemorySpace>& spaces, const std::string& space) {
  for (const hw::MemorySpace& item : spaces) {
    if (item.id == space) return item.size;
  }
  throw shared::CoreError(api::ERROR_UNKNOWN_SPACE, "没有这个内存空间：" + space);
}

/**
 * 把范围换成实际的字节数：length 为 0 时取到空间末尾；
 * 超出空间抛出 inspector.outOfRange，超过 maximum 抛出 inspector.searchLimit。
 */
std::uint32_t resolveLength(const std::string& space, std::size_t size, std::uint32_t address, std::uint32_t length, std::uint32_t maximum) {
  if (address >= size) throw shared::CoreError(api::ERROR_OUT_OF_RANGE, "空间 " + space + " 的大小是 " + std::to_string(size) + " 字节，起始地址 " + std::to_string(address) + " 超出范围");
  const std::size_t actual = length == 0 ? size - address : length;
  if (actual > size - address) throw shared::CoreError(api::ERROR_OUT_OF_RANGE, "空间 " + space + " 的大小是 " + std::to_string(size) + " 字节，访问 " + std::to_string(address) + " 起的 " + std::to_string(actual) + " 字节超出范围");
  if (actual > maximum) throw shared::CoreError(api::ERROR_SEARCH_LIMIT, "范围 " + std::to_string(actual) + " 字节超过上限 " + std::to_string(maximum) + " 字节，请缩小范围");
  return static_cast<std::uint32_t>(actual);
}

}  // namespace

api::SearchProgress LocalInspectorService::searchStart(const api::SearchOptions& options, api::SearchCompare compare, std::optional<std::int64_t> value) {
  try {
    MemorySearch::validate(options);
    if (MemorySearch::comparesWithPrevious(compare)) invalidSearch("开始搜索时还没有上一次的快照，不能用 changed、unchanged、increased、decreased");
    api::SearchOptions resolved = options;
    resolved.length = resolveLength(options.space, spaceSize(listSpaces(), options.space), options.address, options.length, MemorySearch::MAX_LENGTH);
    if (resolved.length < resolved.width) invalidSearch("搜索范围比数值宽度还短");
    {
      std::lock_guard lock(searchMutex_);
      if (searches_.size() >= MAX_SEARCHES) throw shared::CoreError(api::ERROR_SEARCH_LIMIT, "同时进行的搜索最多 " + std::to_string(MAX_SEARCHES) + " 个，先结束不用的");
    }
    auto snapshot = readMemory(resolved.space, resolved.address, resolved.length);
    std::lock_guard lock(searchMutex_);
    if (searches_.size() >= MAX_SEARCHES) throw shared::CoreError(api::ERROR_SEARCH_LIMIT, "同时进行的搜索最多 " + std::to_string(MAX_SEARCHES) + " 个，先结束不用的");
    const std::uint32_t id = nextSearchId_;
    MemorySearch search(id, resolved, snapshot);
    search.filter(compare, value, std::move(snapshot));
    ++nextSearchId_;
    return searches_.emplace(id, std::move(search)).first->second.status();
  } catch (const shared::search::SearchError& error) {
    invalidSearch(error.what());
  }
}

api::SearchProgress LocalInspectorService::searchFilter(std::uint32_t id, api::SearchCompare compare, std::optional<std::int64_t> value) {
  api::SearchOptions options;
  {
    std::lock_guard lock(searchMutex_);
    const auto found = searches_.find(id);
    if (found == searches_.end()) throw shared::CoreError(api::ERROR_NO_SEARCH, "没有编号为 " + std::to_string(id) + " 的搜索");
    options = found->second.status().options;
  }
  auto snapshot = readMemory(options.space, options.address, options.length);
  std::lock_guard lock(searchMutex_);
  const auto found = searches_.find(id);
  if (found == searches_.end()) throw shared::CoreError(api::ERROR_NO_SEARCH, "没有编号为 " + std::to_string(id) + " 的搜索");
  try {
    found->second.filter(compare, value, std::move(snapshot));
  } catch (const shared::search::SearchError& error) {
    invalidSearch(error.what());
  }
  return found->second.status();
}

api::SearchListing LocalInspectorService::searchList(std::uint32_t id, std::uint32_t offset, std::uint32_t limit) {
  std::lock_guard lock(searchMutex_);
  const auto found = searches_.find(id);
  if (found == searches_.end()) throw shared::CoreError(api::ERROR_NO_SEARCH, "没有编号为 " + std::to_string(id) + " 的搜索");
  return {found->second.status(), found->second.list(offset, limit)};
}

void LocalInspectorService::searchClose(std::uint32_t id) {
  std::lock_guard lock(searchMutex_);
  if (searches_.erase(id) == 0) throw shared::CoreError(api::ERROR_NO_SEARCH, "没有编号为 " + std::to_string(id) + " 的搜索");
}

api::FindReport LocalInspectorService::findMemory(const std::string& space, std::uint32_t address, std::uint32_t length, const std::vector<std::uint8_t>& pattern, const std::vector<std::uint8_t>& mask, std::uint32_t limit) {
  if (pattern.empty() || pattern.size() > 256) invalidSearch("要找的字节序列必须有 1 到 256 个字节");
  if (!mask.empty() && mask.size() != pattern.size()) invalidSearch("mask 的长度必须与 pattern 相同");
  const std::uint32_t actual = resolveLength(space, spaceSize(listSpaces(), space), address, length, MAX_SCAN_BYTES);
  api::FindReport report;
  if (actual < pattern.size()) return report;
  const auto data = readMemory(space, address, actual);
  for (std::size_t offset = 0; offset + pattern.size() <= data.size(); ++offset) {
    bool same = true;
    for (std::size_t index = 0; index < pattern.size(); ++index) {
      const std::uint8_t bits = mask.empty() ? 0xFFU : mask[index];
      if (((data[offset + index] ^ pattern[index]) & bits) != 0) {
        same = false;
        break;
      }
    }
    if (!same) continue;
    ++report.total;
    if (report.addresses.size() < limit) report.addresses.push_back(address + static_cast<std::uint32_t>(offset));
  }
  return report;
}

api::DumpReport LocalInspectorService::dumpMemory(const std::string& space, std::uint32_t address, std::uint32_t length, const std::string& fileName) {
  translateErrors([&] { files_->validateName(fileName); });
  const std::uint32_t actual = resolveLength(space, spaceSize(listSpaces(), space), address, length, MAX_SCAN_BYTES);
  const auto bytes = readMemory(space, address, actual);
  api::DumpReport report;
  translateErrors([&] { report.file = files_->writeBytes(fileName, bytes); });
  report.size = bytes.size();
  return report;
}

std::size_t LocalInspectorService::loadMemory(const std::string& fileName, const std::string& space, std::uint32_t address) {
  std::vector<std::uint8_t> bytes;
  translateErrors([&] {
    files_->validateName(fileName);
    bytes = files_->readBytes(fileName, MAX_SCAN_BYTES);
  });
  if (bytes.empty()) invalidSearch("文件 " + fileName + " 是空的");
  return writeMemory(space, address, bytes);
}

void LocalInspectorService::accessStart(const hw::AccessLogSpec& spec) {
  inspect([&](rt::DebugContext& context) { extensionsOf(context).startAccessLog(spec); });
}

void LocalInspectorService::accessStop() {
  inspect([&](rt::DebugContext& context) {
    hw::DebugExtensions& extensions = extensionsOf(context);
    if (!extensions.accessLog().has_value()) throw shared::CoreError(api::ERROR_NO_ACCESS_LOG, "还没有开始过访问记录");
    extensions.stopAccessLog();
  });
}

hw::AccessLogOutput LocalInspectorService::accessGet() {
  hw::AccessLogOutput output;
  inspect([&](rt::DebugContext& context) {
    auto current = extensionsOf(context).accessLog();
    if (!current.has_value()) throw shared::CoreError(api::ERROR_NO_ACCESS_LOG, "还没有开始过访问记录");
    output = std::move(*current);
  });
  return output;
}

std::vector<api::EvaluationResult> LocalInspectorService::evaluate(const std::vector<std::string>& expressions) {
  std::vector<api::EvaluationResult> results;
  inspect([&](rt::DebugContext& context) {
    hw::DebugExtensions& extensions = extensionsOf(context);
    for (const std::string& expression : expressions) {
      api::EvaluationResult result;
      result.expression = expression;
      try {
        result.value = extensions.evaluate(expression);
      } catch (const shared::CoreError& error) {
        result.error = error.what();
      }
      results.push_back(std::move(result));
    }
  });
  return results;
}

std::vector<hw::AudioChannelState> LocalInspectorService::audioChannels() {
  std::vector<hw::AudioChannelState> channels;
  inspect([&](rt::DebugContext& context) { channels = audioPortOf(context).channelStates(); });
  return channels;
}

std::uint32_t LocalInspectorService::audioMute(std::uint32_t mask) {
  std::uint32_t current = 0;
  inspect([&](rt::DebugContext& context) {
    hw::AudioDebugPort& port = audioPortOf(context);
    port.setMuteMask(mask);
    current = port.muteMask();
  });
  return current;
}

void LocalInspectorService::audioRecordStart(std::uint32_t maxSeconds) {
  translateErrors([&] { runtime_->startAudioCapture(maxSeconds); });
}

api::AudioRecordingReport LocalInspectorService::audioRecordStop(const std::string& fileName) {
  translateErrors([&] { files_->validateName(fileName); });
  std::optional<rt::AudioCapture> capture;
  translateErrors([&] { capture = runtime_->stopAudioCapture(); });
  if (!capture.has_value()) throw shared::CoreError(api::ERROR_NO_AUDIO_RECORDING, "没有在录声音（没有开始过，或主机已经换过）");
  api::AudioRecordingReport report;
  report.sampleRate = capture->sampleRate;
  report.samples = capture->samples.size();
  report.truncated = capture->truncated;
  const auto wav = encodeWavMono16(capture->samples, capture->sampleRate);
  translateErrors([&] { report.file = files_->writeBytes(fileName, wav); });
  return report;
}

api::PpuViewReport LocalInspectorService::ppuView(const api::PpuViewOptions& options) {
  if (options.view != "patternTables" && options.view != "nameTables" && options.view != "sprites" && options.view != "palette") throw shared::CoreError(api::ERROR_INVALID_VIEW, "view 只能是 patternTables、nameTables、sprites 或 palette");
  std::string fileName = options.file;
  if (!fileName.empty()) {
    if (fileName.size() < 4 || fileName.compare(fileName.size() - 4, 4, ".png") != 0) fileName += ".png";
    translateErrors([&] { files_->validateName(fileName); });
  }
  PpuViewInput input;
  inspect([&](rt::DebugContext& context) {
    const auto modules = context.debugger.stateModules();
    if (std::find(modules.begin(), modules.end(), "ppu") == modules.end()) throw shared::CoreError(api::ERROR_UNSUPPORTED, "这个主机没有 PPU");
    bool fcStyle = false;
    std::int64_t control = 0;
    for (const hw::StateField& field : context.debugger.readState("ppu")) {
      if (field.name == "fineX") fcStyle = true;
      if (field.name == "control") control = field.value;
    }
    if (!fcStyle) throw shared::CoreError(api::ERROR_UNSUPPORTED, "只支持 FC 结构的 PPU（学习机的 6576 显示模式等不支持）");
    input.memory.resize(0x4000);
    context.debugger.readMemory("ppu", 0, input.memory);
    try {
      input.oam.resize(256);
      context.debugger.readMemory("chip.oam", 0, input.oam);
    } catch (const shared::CoreError&) {
      input.oam.clear();
    }
    input.colors = context.debugger.colorTable();
    input.spritesHigh = (control & 0x08) != 0;
    input.backgroundHigh = (control & 0x10) != 0;
    input.tallSprites = (control & 0x20) != 0;
  });
  PpuViewImage image;
  unsigned scale = options.scale;
  if (options.view == "patternTables") {
    scale = scale == 0 ? 2 : scale;
    image = renderPatternTables(input, options.palette, scale);
  } else if (options.view == "nameTables") {
    scale = scale == 0 ? 1 : scale;
    image = renderNameTables(input, scale);
  } else if (options.view == "sprites") {
    scale = scale == 0 ? 4 : scale;
    image = renderSprites(input, scale);
  } else {
    scale = scale == 0 ? 1 : scale;
    image = renderPalette(input, scale);
  }
  api::PpuViewReport report;
  report.width = image.width;
  report.height = image.height;
  report.scale = scale;
  report.text = std::move(image.text);
  translateErrors([&] {
    report.png = files_->encodePng(image.width, image.height, image.rgba);
    if (!fileName.empty()) report.file = files_->writeBytes(fileName, report.png);
  });
  return report;
}

std::size_t LocalInspectorService::symbolsLoad(std::vector<api::SymbolInfo> symbols, bool replace) {
  std::lock_guard lock(symbolMutex_);
  symbols_.load(std::move(symbols), replace);
  return symbols_.size();
}

api::SymbolFindReport LocalInspectorService::symbolsFind(const std::string& query, std::uint32_t limit) {
  std::lock_guard lock(symbolMutex_);
  std::size_t total = 0;
  api::SymbolFindReport report;
  report.symbols = symbols_.find(query, limit, total);
  report.total = total;
  return report;
}

std::vector<api::SymbolMatch> LocalInspectorService::symbolsResolve(const std::vector<std::uint32_t>& addresses, std::uint32_t maxOffset) {
  std::lock_guard lock(symbolMutex_);
  std::vector<api::SymbolMatch> matches;
  for (const std::uint32_t address : addresses) {
    if (const auto match = symbols_.resolve(address, maxOffset)) matches.push_back(*match);
  }
  return matches;
}

std::size_t LocalInspectorService::symbolsClear() {
  std::lock_guard lock(symbolMutex_);
  const std::size_t removed = symbols_.size();
  symbols_.clear();
  return removed;
}

std::vector<api::MemoryMapEntry> LocalInspectorService::memoryMap(const std::string& space, std::uint32_t address, std::uint32_t length, std::uint32_t granularity) {
  if (space != "cpu" && space != "ppu") throw shared::CoreError(api::ERROR_UNKNOWN_SPACE, "地址映射只能看 cpu 或 ppu 总线：" + space);
  constexpr std::uint32_t MAX_POINTS = 16384;
  const std::uint32_t size = space == "cpu" ? 0x10000U : 0x4000U;
  if (granularity == 0 || (granularity & (granularity - 1)) != 0) invalidSearch("granularity 必须是 2 的幂");
  if (address >= size) throw shared::CoreError(api::ERROR_OUT_OF_RANGE, "起始地址超出 " + space + " 总线的范围");
  const std::uint32_t actual = length == 0 ? size - address : length;
  if (actual > size - address) throw shared::CoreError(api::ERROR_OUT_OF_RANGE, "范围超出 " + space + " 总线的大小");
  if ((actual + granularity - 1) / granularity > MAX_POINTS) invalidSearch("采样点超过 " + std::to_string(MAX_POINTS) + " 个，请缩小范围或加大 granularity");
  std::vector<api::MemoryMapEntry> list;
  inspect([&](rt::DebugContext& context) {
    for (std::uint32_t offset = 0; offset < actual; offset += granularity) {
      const std::uint32_t at = address + offset;
      const hw::AddressTarget target = resolveTarget(context, space, at);
      const std::uint32_t last = std::min(address + actual, at + granularity) - 1;
      if (!list.empty()) {
        api::MemoryMapEntry& previous = list.back();
        const bool same = previous.kind == target.kind && previous.region == target.region && previous.description == target.description;
        // 存储区里的地址要连续（镜像会从头开始，算另一段）；
        // 寄存器和没有设备的地址只看是否同一个设备。
        const bool contiguous = same && (target.region.empty() || target.kind == "register" || previous.offset + (previous.last - previous.first + 1) == target.offset);
        if (contiguous) {
          previous.last = last;
          continue;
        }
      }
      list.push_back({at, last, target.kind, target.region, target.offset, target.description});
    }
  });
  return list;
}

api::MovieReport LocalInspectorService::movieReport() {
  const rt::MovieStatus status = runtime_->movieStatus();
  api::MovieReport report;
  report.frame = status.frame;
  std::lock_guard<std::mutex> lock(movieMutex_);
  report.stored = movie_.has_value();
  if (status.mode == rt::MovieMode::Recording) {
    report.mode = "recording";
    report.events = status.events;
  } else if (status.mode == rt::MovieMode::Playing) {
    report.mode = "playing";
    report.events = status.events;
    report.frames = status.length;
  } else if (movie_.has_value()) {
    report.events = movie_->events.size();
    report.frames = movie_->frames;
  }
  return report;
}

api::MovieReport LocalInspectorService::movieRecord(bool restart) {
  translateErrors([&] {
    if (restart) runtime_->reset(rt::ResetKind::Hard);
    runtime_->startMovieRecording();
  });
  return movieReport();
}

api::MovieReport LocalInspectorService::movieStop() {
  const rt::MovieStatus status = runtime_->movieStatus();
  if (status.mode == rt::MovieMode::Idle) throw shared::CoreError(api::ERROR_NO_MOVIE, "没有在录制，也没有在回放");
  if (status.mode == rt::MovieMode::Recording) {
    std::optional<rt::MovieData> data = runtime_->stopMovieRecording();
    if (data.has_value()) {
      std::lock_guard<std::mutex> lock(movieMutex_);
      movie_ = std::move(data);
    }
  } else {
    runtime_->stopMoviePlayback();
  }
  return movieReport();
}

api::MovieReport LocalInspectorService::moviePlay(bool restart) {
  rt::MovieData data;
  {
    std::lock_guard<std::mutex> lock(movieMutex_);
    if (!movie_.has_value()) throw shared::CoreError(api::ERROR_NO_MOVIE, "内存里没有录像：先录一段，或读一个录像文件");
    data = *movie_;
  }
  translateErrors([&] {
    if (restart) runtime_->reset(rt::ResetKind::Hard);
    runtime_->startMoviePlayback(std::move(data));
  });
  return movieReport();
}

api::MovieReport LocalInspectorService::movieStatus() { return movieReport(); }

api::MovieReport LocalInspectorService::movieSave(const std::string& fileName) {
  std::vector<std::uint8_t> bytes;
  {
    std::lock_guard<std::mutex> lock(movieMutex_);
    if (!movie_.has_value()) throw shared::CoreError(api::ERROR_NO_MOVIE, "内存里没有录像：先录一段，或读一个录像文件");
    translateErrors([&] { files_->validateName(fileName); });
    bytes = movieCodec_->encode(*movie_);
  }
  std::string path;
  translateErrors([&] { path = files_->writeBytes(fileName, bytes); });
  api::MovieReport report = movieReport();
  report.file = std::move(path);
  return report;
}

api::MovieReport LocalInspectorService::movieLoad(const std::string& fileName) {
  std::vector<std::uint8_t> bytes;
  translateErrors([&] {
    files_->validateName(fileName);
    bytes = files_->readBytes(fileName, MAX_MOVIE_FILE_BYTES);
  });
  rt::MovieData data = movieCodec_->decode(bytes);
  {
    std::lock_guard<std::mutex> lock(movieMutex_);
    movie_ = std::move(data);
  }
  return movieReport();
}

}  // namespace ember::logic::inspector
