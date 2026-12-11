/*
 * ------------------------------------------------------------------------
 * 名称：inspector-requests.cpp
 * 说明：inspector 模块的请求登记，见 inspector-requests.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：readMemory 的 data 以 nlohmann::json::binary 放在结果里，调试服务据此改发二进制帧。
 * ------------------------------------------------------------------------
 */

#include "requests/inspector/inspector-requests.hpp"

#include <utility>

#include "contracts/inspector/generated/inspector.hpp"
#include "contracts/inspector/inspector-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::requests::inspector {

namespace contract = ::ember::contracts::inspector;

namespace {

namespace hw = ::ember::contracts::hardware;

/** 记录的默认行数上限，与 Schema 里的说明一致。 */
constexpr std::int64_t DEFAULT_RECORDER_LINES = 100000;

/** 反汇编的默认条数，与 Schema 里的说明一致。 */
constexpr std::int64_t DEFAULT_DISASSEMBLE_COUNT = 16;

/** 事件记录的默认容量与默认读取个数，记录读取的默认行数，与 Schema 里的说明一致。 */
constexpr std::int64_t DEFAULT_EVENT_CAPACITY = 65536;
constexpr std::int64_t DEFAULT_EVENT_READ = 20000;
constexpr std::int64_t DEFAULT_TRACE_READ_LINES = 1000;

contract::Breakpoint breakpointToWire(const hw::Breakpoint& breakpoint) {
  contract::Breakpoint wire;
  wire.id = breakpoint.id;
  wire.kind = hw::breakpointKindName(breakpoint.kind);
  wire.address = breakpoint.first;
  wire.endAddress = breakpoint.last;
  wire.hits = static_cast<std::int64_t>(breakpoint.hits);
  wire.enabled = breakpoint.enabled;
  if (!breakpoint.condition.empty()) wire.condition = breakpoint.condition;
  return wire;
}

std::string callKindName(hw::CallKind kind) {
  switch (kind) {
    case hw::CallKind::Jsr:
      return "jsr";
    case hw::CallKind::Irq:
      return "irq";
    case hw::CallKind::Nmi:
      return "nmi";
    case hw::CallKind::Brk:
      return "brk";
    case hw::CallKind::Root:
      return "root";
  }
  return "";
}

std::string eventKindName(hw::EventKind kind) {
  switch (kind) {
    case hw::EventKind::Read:
      return "read";
    case hw::EventKind::Write:
      return "write";
    case hw::EventKind::Irq:
      return "irq";
    case hw::EventKind::Nmi:
      return "nmi";
    case hw::EventKind::Brk:
      return "brk";
  }
  return "";
}

std::vector<contract::ProfileEntry> profileEntriesToWire(const hw::ProfileReport& report) {
  std::vector<contract::ProfileEntry> entries;
  entries.reserve(report.entries.size());
  for (const auto& entry : report.entries) {
    entries.push_back({callKindName(entry.kind), entry.address, static_cast<std::int64_t>(entry.calls), static_cast<std::int64_t>(entry.inclusiveCycles), static_cast<std::int64_t>(entry.exclusiveCycles)});
  }
  return entries;
}

contract::ModuleState toWire(const contract::StateReport& state) {
  contract::ModuleState wire;
  wire.module = state.module;
  wire.writable = state.writable;
  for (const auto& field : state.fields) wire.fields.push_back({field.name, field.value, field.description});
  return wire;
}

/** 搜索结果列表与查找结果的默认个数、访问记录的默认条目数，与 Schema 里的说明一致。 */
constexpr std::int64_t DEFAULT_SEARCH_LIST = 100;
constexpr std::int64_t DEFAULT_ACCESS_ENTRIES = 1024;
/** 声音录制的默认最长秒数，与 Schema 里的说明一致。 */
constexpr std::int64_t DEFAULT_AUDIO_SECONDS = 30;
/** 地址映射的默认采样间隔，与 Schema 里的说明一致。 */
constexpr std::int64_t DEFAULT_MAP_GRANULARITY = 256;

contract::MovieInfo movieWire(const contract::MovieReport& report) {
  contract::MovieInfo wire;
  wire.mode = report.mode;
  wire.frame = static_cast<std::int64_t>(report.frame);
  wire.events = static_cast<std::int64_t>(report.events);
  wire.frames = static_cast<std::int64_t>(report.frames);
  wire.stored = report.stored;
  if (!report.file.empty()) wire.file = report.file;
  return wire;
}

contract::SearchCompare parseSearchCompare(const std::string& name) {
  static const std::pair<const char*, contract::SearchCompare> NAMES[] = {
      {"equal", contract::SearchCompare::Equal},         {"notEqual", contract::SearchCompare::NotEqual},   {"greater", contract::SearchCompare::Greater},     {"greaterEqual", contract::SearchCompare::GreaterEqual},
      {"less", contract::SearchCompare::Less},           {"lessEqual", contract::SearchCompare::LessEqual}, {"changed", contract::SearchCompare::Changed},     {"unchanged", contract::SearchCompare::Unchanged},
      {"increased", contract::SearchCompare::Increased}, {"decreased", contract::SearchCompare::Decreased}};
  for (const auto& [text, compare] : NAMES) {
    if (name == text) return compare;
  }
  // Schema 已限定取值，其余只有 any。
  return contract::SearchCompare::Any;
}

contract::SearchStatus searchToWire(const contract::SearchProgress& progress) {
  contract::SearchStatus wire;
  wire.id = progress.id;
  wire.space = progress.options.space;
  wire.address = progress.options.address;
  wire.length = progress.options.length;
  wire.width = progress.options.width;
  wire.isSigned = progress.options.isSigned;
  wire.bigEndian = progress.options.bigEndian;
  wire.count = static_cast<std::int64_t>(progress.count);
  return wire;
}

/** Schema 已限定每项在 0 到 255 之间。 */
std::vector<std::uint8_t> toBytes(const std::vector<std::int64_t>& values) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(values.size());
  for (const auto value : values) bytes.push_back(static_cast<std::uint8_t>(value));
  return bytes;
}

}  // namespace

void addInspectorRequests(platform::RequestRouter& router, std::shared_ptr<contract::InspectorService> service) {
  router.add("inspector", contract::INSPECTOR_LIST_SPACES_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorListSpacesParams(params, "params"));
    contract::InspectorListSpacesResult result;
    for (const auto& space : service->listSpaces()) result.spaces.push_back({space.id, space.description, static_cast<std::int64_t>(space.size), space.writable});
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_READ_MEMORY_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorReadMemoryParams(params, "params");
    auto bytes = service->readMemory(parsed.space, static_cast<std::uint32_t>(parsed.address), static_cast<std::uint32_t>(parsed.length));
    contract::InspectorReadMemoryResult result;
    result.space = parsed.space;
    result.address = parsed.address;
    result.length = parsed.length;
    nlohmann::json json(result);
    json["data"] = nlohmann::json::binary(std::move(bytes));
    return json;
  });
  router.add("inspector", contract::INSPECTOR_WRITE_MEMORY_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorWriteMemoryParams(params, "params");
    std::vector<std::uint8_t> bytes;
    bytes.reserve(parsed.bytes.size());
    for (const auto value : parsed.bytes) bytes.push_back(static_cast<std::uint8_t>(value));
    const auto written = service->writeMemory(parsed.space, static_cast<std::uint32_t>(parsed.address), bytes);
    return nlohmann::json(contract::InspectorWriteMemoryResult{parsed.space, parsed.address, static_cast<std::int64_t>(written)});
  });
  router.add("inspector", contract::INSPECTOR_RESOLVE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorResolveParams(params, "params");
    const auto target = service->resolve(parsed.space, static_cast<std::uint32_t>(parsed.address));
    contract::AddressInfo wire;
    wire.kind = target.kind;
    if (!target.region.empty()) {
      wire.region = target.region;
      wire.offset = static_cast<std::int64_t>(target.offset);
    }
    wire.description = target.description;
    return nlohmann::json(contract::InspectorResolveResult{wire});
  });
  router.add("inspector", contract::INSPECTOR_GET_STATE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorGetStateParams(params, "params");
    contract::InspectorGetStateResult result;
    for (const auto& state : service->getState(parsed.module)) result.states.push_back(toWire(state));
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_SNAPSHOT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSnapshotParams(params, "params");
    const auto report = service->snapshot(parsed.module);
    contract::InspectorSnapshotResult result;
    result.cycles = static_cast<std::int64_t>(report.cycles);
    for (const auto& state : report.states) result.states.push_back(toWire(state));
    for (const auto& breakpoint : report.breakpoints) result.breakpoints.push_back(breakpointToWire(breakpoint));
    for (const auto& watch : report.watches) result.watches.push_back({watch.path, watch.value});
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_WATCH_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorWatchParams(params, "params");
    const auto watch = service->watch(parsed.path);
    return nlohmann::json(contract::InspectorWatchResult{{watch.path, watch.value}});
  });
  router.add("inspector", contract::INSPECTOR_UNWATCH_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorUnwatchParams(params, "params");
    service->unwatch(parsed.path);
    return nlohmann::json(contract::InspectorUnwatchResult{});
  });
  router.add("inspector", contract::INSPECTOR_DISASSEMBLE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorDisassembleParams(params, "params");
    contract::InspectorDisassembleResult result;
    for (const auto& line : service->disassemble(static_cast<std::uint16_t>(parsed.address), static_cast<std::uint32_t>(parsed.count.value_or(DEFAULT_DISASSEMBLE_COUNT)))) {
      contract::DisassembledInstruction wire;
      wire.address = line.address;
      wire.bytes = line.bytes;
      wire.text = line.text;
      wire.unofficial = line.unofficial;
      result.instructions.push_back(std::move(wire));
    }
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_CDL_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorCdlStartParams(params, "params"));
    return nlohmann::json(contract::InspectorCdlStartResult{static_cast<std::int64_t>(service->startCdl().size)});
  });
  router.add("inspector", contract::INSPECTOR_CDL_STOP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorCdlStopParams(params, "params"));
    const auto report = service->stopCdl();
    return nlohmann::json(contract::InspectorCdlStopResult{static_cast<std::int64_t>(report.size), static_cast<std::int64_t>(report.codeBytes), static_cast<std::int64_t>(report.dataBytes)});
  });
  router.add("inspector", contract::INSPECTOR_CDL_SAVE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorCdlSaveParams(params, "params");
    const auto report = service->saveCdl(parsed.file.value_or(""));
    return nlohmann::json(contract::InspectorCdlSaveResult{report.file, static_cast<std::int64_t>(report.size), static_cast<std::int64_t>(report.codeBytes), static_cast<std::int64_t>(report.dataBytes)});
  });
  router.add("inspector", contract::INSPECTOR_TRACE_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorTraceStartParams(params, "params");
    hw::RecorderSpec spec;
    spec.kind = parsed.kind == "io" ? hw::RecorderKind::Io : (parsed.kind == "irq" ? hw::RecorderKind::Irq : hw::RecorderKind::Instruction);
    spec.maxLines = static_cast<std::uint32_t>(parsed.maxLines.value_or(DEFAULT_RECORDER_LINES));
    spec.unique = parsed.unique.value_or(false);
    spec.ring = parsed.ring.value_or(false);
    return nlohmann::json(contract::InspectorTraceStartResult{static_cast<std::int64_t>(service->startRecording(spec, parsed.file.value_or("")))});
  });
  router.add("inspector", contract::INSPECTOR_TRACE_STOP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorTraceStopParams(params, "params");
    const auto report = service->stopRecording(static_cast<std::uint32_t>(parsed.id), false);
    return nlohmann::json(contract::InspectorTraceStopResult{report.file, static_cast<std::int64_t>(report.lines), report.truncated});
  });
  router.add("inspector", contract::INSPECTOR_CALL_LOG_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorCallLogStartParams(params, "params");
    hw::RecorderSpec spec;
    spec.kind = hw::RecorderKind::Call;
    spec.address = static_cast<std::uint16_t>(parsed.address);
    spec.stackBytes = static_cast<std::uint8_t>(parsed.stackBytes.value_or(0));
    for (const auto& range : parsed.ranges.value_or(std::vector<contract::MemoryRangeSpec>{})) spec.ranges.push_back({static_cast<std::uint16_t>(range.address), static_cast<std::uint16_t>(range.length)});
    for (const auto& condition : parsed.skip.value_or(std::vector<contract::ByteCondition>{})) spec.skip.push_back({static_cast<std::uint16_t>(condition.address), static_cast<std::uint8_t>(condition.value)});
    spec.maxLines = static_cast<std::uint32_t>(parsed.maxLines.value_or(DEFAULT_RECORDER_LINES));
    return nlohmann::json(contract::InspectorCallLogStartResult{static_cast<std::int64_t>(service->startRecording(spec, parsed.file.value_or("")))});
  });
  router.add("inspector", contract::INSPECTOR_CALL_LOG_STOP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorCallLogStopParams(params, "params");
    const auto report = service->stopRecording(static_cast<std::uint32_t>(parsed.id), true);
    return nlohmann::json(contract::InspectorCallLogStopResult{report.file, static_cast<std::int64_t>(report.lines), report.truncated});
  });
  router.add("inspector", contract::INSPECTOR_ADD_BREAKPOINT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorAddBreakpointParams(params, "params");
    // Schema 已限定种类的取值，这里一定认得。
    const hw::BreakpointKind kind = hw::parseBreakpointKind(parsed.kind).value_or(hw::BreakpointKind::Execute);
    if (hw::breakpointHasAddress(kind) && !parsed.address.has_value()) {
      throw shared::CoreError(contract::ERROR_INVALID_BREAKPOINT, "此种断点要给 address");
    }
    const auto first = static_cast<std::uint16_t>(parsed.address.value_or(0));
    const auto last = static_cast<std::uint16_t>(parsed.endAddress.value_or(parsed.address.value_or(0)));
    return nlohmann::json(contract::InspectorAddBreakpointResult{breakpointToWire(service->addBreakpoint(kind, first, last, parsed.condition.value_or("")))});
  });
  router.add("inspector", contract::INSPECTOR_UPDATE_BREAKPOINT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorUpdateBreakpointParams(params, "params");
    return nlohmann::json(contract::InspectorUpdateBreakpointResult{breakpointToWire(service->updateBreakpoint(static_cast<std::uint32_t>(parsed.id), parsed.enabled, parsed.condition))});
  });
  router.add("inspector", contract::INSPECTOR_CALL_STACK_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorCallStackParams(params, "params"));
    contract::InspectorCallStackResult result;
    for (const auto& frame : service->callStack()) result.frames.push_back({callKindName(frame.kind), frame.callAddress, frame.targetAddress, frame.returnAddress, frame.stackPointer});
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_PROFILER_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorProfilerStartParams(params, "params"));
    service->startProfiler();
    return nlohmann::json(contract::InspectorProfilerStartResult{});
  });
  router.add("inspector", contract::INSPECTOR_PROFILER_STOP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorProfilerStopParams(params, "params"));
    const auto report = service->stopProfiler();
    return nlohmann::json(contract::InspectorProfilerStopResult{report.active, static_cast<std::int64_t>(report.totalCycles), profileEntriesToWire(report)});
  });
  router.add("inspector", contract::INSPECTOR_PROFILER_GET_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorProfilerGetParams(params, "params"));
    const auto report = service->profile();
    return nlohmann::json(contract::InspectorProfilerGetResult{report.active, static_cast<std::int64_t>(report.totalCycles), profileEntriesToWire(report)});
  });
  router.add("inspector", contract::INSPECTOR_EVENTS_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorEventsStartParams(params, "params");
    service->startEventLog(static_cast<std::uint32_t>(parsed.maxEvents.value_or(DEFAULT_EVENT_CAPACITY)));
    return nlohmann::json(contract::InspectorEventsStartResult{});
  });
  router.add("inspector", contract::INSPECTOR_EVENTS_STOP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorEventsStopParams(params, "params"));
    service->stopEventLog();
    return nlohmann::json(contract::InspectorEventsStopResult{});
  });
  router.add("inspector", contract::INSPECTOR_EVENTS_GET_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorEventsGetParams(params, "params");
    std::optional<std::uint64_t> fromFrame;
    if (parsed.fromFrame.has_value()) fromFrame = static_cast<std::uint64_t>(*parsed.fromFrame);
    const auto output = service->eventLog(fromFrame, static_cast<std::uint32_t>(parsed.maxEvents.value_or(DEFAULT_EVENT_READ)));
    contract::InspectorEventsGetResult result;
    result.active = output.active;
    result.frame = static_cast<std::int64_t>(output.frame);
    result.dropped = static_cast<std::int64_t>(output.dropped);
    result.events.reserve(output.events.size());
    for (const auto& event : output.events) {
      result.events.push_back({static_cast<std::int64_t>(event.frame), event.scanline, event.dot, eventKindName(event.kind), event.address, event.value, event.pc, static_cast<std::int64_t>(event.cycles)});
    }
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_GET_PALETTE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorGetPaletteParams(params, "params"));
    auto bytes = service->palette();
    contract::InspectorGetPaletteResult result;
    result.count = static_cast<std::int64_t>(bytes.size() / 4);
    nlohmann::json json(result);
    json["data"] = nlohmann::json::binary(std::move(bytes));
    return json;
  });
  router.add("inspector", contract::INSPECTOR_TRACE_READ_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorTraceReadParams(params, "params");
    const auto slice = service->readRecording(static_cast<std::uint32_t>(parsed.id), static_cast<std::uint64_t>(parsed.from.value_or(0)), static_cast<std::uint32_t>(parsed.maxLines.value_or(DEFAULT_TRACE_READ_LINES)));
    contract::InspectorTraceReadResult result;
    result.first = static_cast<std::int64_t>(slice.first);
    result.total = static_cast<std::int64_t>(slice.total);
    result.oldest = static_cast<std::int64_t>(slice.oldest);
    result.truncated = slice.truncated;
    result.lines = slice.lines;
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_LIST_BREAKPOINTS_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorListBreakpointsParams(params, "params"));
    contract::InspectorListBreakpointsResult result;
    for (const auto& breakpoint : service->listBreakpoints()) result.breakpoints.push_back(breakpointToWire(breakpoint));
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_REMOVE_BREAKPOINT_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorRemoveBreakpointParams(params, "params");
    service->removeBreakpoint(static_cast<std::uint32_t>(parsed.id));
    return nlohmann::json(contract::InspectorRemoveBreakpointResult{});
  });
  router.add("inspector", contract::INSPECTOR_CLEAR_BREAKPOINTS_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorClearBreakpointsParams(params, "params"));
    return nlohmann::json(contract::InspectorClearBreakpointsResult{static_cast<std::int64_t>(service->clearBreakpoints())});
  });
  router.add("inspector", contract::INSPECTOR_SET_STATE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSetStateParams(params, "params");
    std::vector<contracts::hardware::StateField> fields;
    for (const auto& field : parsed.fields) fields.push_back({field.name, field.value, field.description.value_or("")});
    return nlohmann::json(contract::InspectorSetStateResult{toWire(service->setState(parsed.module, fields))});
  });
  router.add("inspector", contract::INSPECTOR_SEARCH_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSearchStartParams(params, "params");
    contract::SearchOptions options;
    options.space = parsed.space;
    options.address = static_cast<std::uint32_t>(parsed.address.value_or(0));
    options.length = static_cast<std::uint32_t>(parsed.length.value_or(0));
    options.width = static_cast<unsigned>(parsed.width.value_or(1));
    options.isSigned = parsed.isSigned.value_or(false);
    options.bigEndian = parsed.bigEndian.value_or(false);
    return nlohmann::json(contract::InspectorSearchStartResult{searchToWire(service->searchStart(options, parseSearchCompare(parsed.compare.value_or("any")), parsed.value))});
  });
  router.add("inspector", contract::INSPECTOR_SEARCH_FILTER_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSearchFilterParams(params, "params");
    return nlohmann::json(contract::InspectorSearchFilterResult{searchToWire(service->searchFilter(static_cast<std::uint32_t>(parsed.id), parseSearchCompare(parsed.compare), parsed.value))});
  });
  router.add("inspector", contract::INSPECTOR_SEARCH_LIST_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSearchListParams(params, "params");
    const auto listing = service->searchList(static_cast<std::uint32_t>(parsed.id), static_cast<std::uint32_t>(parsed.offset.value_or(0)), static_cast<std::uint32_t>(parsed.limit.value_or(DEFAULT_SEARCH_LIST)));
    contract::InspectorSearchListResult result;
    result.search = searchToWire(listing.status);
    for (const auto& match : listing.matches) result.matches.push_back({match.address, match.value, match.previous});
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_SEARCH_CLOSE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSearchCloseParams(params, "params");
    service->searchClose(static_cast<std::uint32_t>(parsed.id));
    return nlohmann::json(contract::InspectorSearchCloseResult{});
  });
  router.add("inspector", contract::INSPECTOR_FIND_MEMORY_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorFindMemoryParams(params, "params");
    const auto report = service->findMemory(parsed.space, static_cast<std::uint32_t>(parsed.address.value_or(0)), static_cast<std::uint32_t>(parsed.length.value_or(0)), toBytes(parsed.pattern), toBytes(parsed.mask.value_or(std::vector<std::int64_t>{})),
                                            static_cast<std::uint32_t>(parsed.limit.value_or(DEFAULT_SEARCH_LIST)));
    contract::InspectorFindMemoryResult result;
    result.total = static_cast<std::int64_t>(report.total);
    for (const auto address : report.addresses) result.addresses.push_back(address);
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_DUMP_MEMORY_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorDumpMemoryParams(params, "params");
    const auto report = service->dumpMemory(parsed.space, static_cast<std::uint32_t>(parsed.address.value_or(0)), static_cast<std::uint32_t>(parsed.length.value_or(0)), parsed.file);
    return nlohmann::json(contract::InspectorDumpMemoryResult{report.file, static_cast<std::int64_t>(report.size)});
  });
  router.add("inspector", contract::INSPECTOR_LOAD_MEMORY_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorLoadMemoryParams(params, "params");
    return nlohmann::json(contract::InspectorLoadMemoryResult{static_cast<std::int64_t>(service->loadMemory(parsed.file, parsed.space, static_cast<std::uint32_t>(parsed.address.value_or(0))))});
  });
  router.add("inspector", contract::INSPECTOR_ACCESS_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorAccessStartParams(params, "params");
    hw::AccessLogSpec spec;
    spec.first = static_cast<std::uint16_t>(parsed.address);
    spec.last = static_cast<std::uint16_t>(parsed.endAddress.value_or(parsed.address));
    spec.reads = parsed.reads.value_or(true);
    spec.writes = parsed.writes.value_or(true);
    spec.maxEntries = static_cast<std::uint32_t>(parsed.maxEntries.value_or(DEFAULT_ACCESS_ENTRIES));
    service->accessStart(spec);
    return nlohmann::json(contract::InspectorAccessStartResult{});
  });
  router.add("inspector", contract::INSPECTOR_ACCESS_STOP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorAccessStopParams(params, "params"));
    service->accessStop();
    return nlohmann::json(contract::InspectorAccessStopResult{});
  });
  router.add("inspector", contract::INSPECTOR_ACCESS_GET_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorAccessGetParams(params, "params"));
    const auto output = service->accessGet();
    contract::InspectorAccessGetResult result;
    result.active = output.active;
    result.total = static_cast<std::int64_t>(output.total);
    result.dropped = static_cast<std::int64_t>(output.dropped);
    for (const auto& entry : output.entries) result.entries.push_back({entry.write ? "write" : "read", entry.pc, static_cast<std::int64_t>(entry.count), entry.minAddress, entry.maxAddress, entry.value, static_cast<std::int64_t>(entry.cycles)});
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_EVALUATE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorEvaluateParams(params, "params");
    contract::InspectorEvaluateResult result;
    for (const auto& item : service->evaluate(parsed.expressions)) {
      contract::EvaluationItem wire;
      wire.expression = item.expression;
      if (item.value.has_value()) wire.value = *item.value;
      if (!item.error.empty()) wire.error = item.error;
      result.results.push_back(std::move(wire));
    }
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_AUDIO_CHANNELS_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorAudioChannelsParams(params, "params"));
    contract::InspectorAudioChannelsResult result;
    for (const auto& channel : service->audioChannels()) result.channels.push_back({channel.name, channel.active, channel.period, channel.output, channel.muted});
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_AUDIO_MUTE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorAudioMuteParams(params, "params");
    return nlohmann::json(contract::InspectorAudioMuteResult{service->audioMute(static_cast<std::uint32_t>(parsed.mask))});
  });
  router.add("inspector", contract::INSPECTOR_AUDIO_RECORD_START_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorAudioRecordStartParams(params, "params");
    service->audioRecordStart(static_cast<std::uint32_t>(parsed.maxSeconds.value_or(DEFAULT_AUDIO_SECONDS)));
    return nlohmann::json(contract::InspectorAudioRecordStartResult{});
  });
  router.add("inspector", contract::INSPECTOR_AUDIO_RECORD_STOP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorAudioRecordStopParams(params, "params");
    const auto report = service->audioRecordStop(parsed.file);
    return nlohmann::json(contract::InspectorAudioRecordStopResult{report.file, report.sampleRate, static_cast<std::int64_t>(report.samples), report.truncated});
  });
  router.add("inspector", contract::INSPECTOR_PPU_VIEW_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorPpuViewParams(params, "params");
    contract::PpuViewOptions options;
    options.view = parsed.view;
    options.palette = static_cast<unsigned>(parsed.palette.value_or(0));
    options.scale = static_cast<unsigned>(parsed.scale.value_or(0));
    options.file = parsed.file.value_or("");
    auto report = service->ppuView(options);
    contract::InspectorPpuViewResult result;
    result.view = parsed.view;
    result.width = report.width;
    result.height = report.height;
    result.scale = report.scale;
    if (!report.text.empty()) result.text = report.text;
    if (!report.file.empty()) result.file = report.file;
    nlohmann::json json(result);
    json["data"] = nlohmann::json::binary(std::move(report.png));
    return json;
  });
  router.add("inspector", contract::INSPECTOR_SYMBOLS_LOAD_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSymbolsLoadParams(params, "params");
    std::vector<contract::SymbolInfo> symbols;
    symbols.reserve(parsed.symbols.size());
    for (const auto& item : parsed.symbols) symbols.push_back({item.name, static_cast<std::uint32_t>(item.address)});
    return nlohmann::json(contract::InspectorSymbolsLoadResult{static_cast<std::int64_t>(service->symbolsLoad(std::move(symbols), parsed.replace.value_or(true)))});
  });
  router.add("inspector", contract::INSPECTOR_SYMBOLS_FIND_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSymbolsFindParams(params, "params");
    const auto report = service->symbolsFind(parsed.query.value_or(""), static_cast<std::uint32_t>(parsed.limit.value_or(DEFAULT_SEARCH_LIST)));
    contract::InspectorSymbolsFindResult result;
    result.total = static_cast<std::int64_t>(report.total);
    for (const auto& symbol : report.symbols) result.symbols.push_back({symbol.name, symbol.address});
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_SYMBOLS_RESOLVE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorSymbolsResolveParams(params, "params");
    std::vector<std::uint32_t> addresses;
    for (const auto address : parsed.addresses) addresses.push_back(static_cast<std::uint32_t>(address));
    contract::InspectorSymbolsResolveResult result;
    for (const auto& match : service->symbolsResolve(addresses, static_cast<std::uint32_t>(parsed.maxOffset.value_or(0)))) result.symbols.push_back({match.address, match.name, match.offset});
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_SYMBOLS_CLEAR_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorSymbolsClearParams(params, "params"));
    return nlohmann::json(contract::InspectorSymbolsClearResult{static_cast<std::int64_t>(service->symbolsClear())});
  });
  router.add("inspector", contract::INSPECTOR_MEMORY_MAP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorMemoryMapParams(params, "params");
    contract::InspectorMemoryMapResult result;
    for (const auto& entry : service->memoryMap(parsed.space, static_cast<std::uint32_t>(parsed.address.value_or(0)), static_cast<std::uint32_t>(parsed.length.value_or(0)), static_cast<std::uint32_t>(parsed.granularity.value_or(DEFAULT_MAP_GRANULARITY)))) {
      contract::MemoryMapRange wire;
      wire.first = entry.first;
      wire.last = entry.last;
      wire.kind = entry.kind;
      if (!entry.region.empty()) {
        wire.region = entry.region;
        wire.offset = static_cast<std::int64_t>(entry.offset);
      }
      wire.description = entry.description;
      result.ranges.push_back(std::move(wire));
    }
    return nlohmann::json(result);
  });
  router.add("inspector", contract::INSPECTOR_MOVIE_RECORD_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorMovieRecordParams(params, "params");
    return nlohmann::json(contract::InspectorMovieRecordResult{movieWire(service->movieRecord(parsed.restart.value_or(false)))});
  });
  router.add("inspector", contract::INSPECTOR_MOVIE_STOP_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorMovieStopParams(params, "params"));
    return nlohmann::json(contract::InspectorMovieStopResult{movieWire(service->movieStop())});
  });
  router.add("inspector", contract::INSPECTOR_MOVIE_PLAY_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorMoviePlayParams(params, "params");
    return nlohmann::json(contract::InspectorMoviePlayResult{movieWire(service->moviePlay(parsed.restart.value_or(false)))});
  });
  router.add("inspector", contract::INSPECTOR_MOVIE_STATUS_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    static_cast<void>(contract::parseInspectorMovieStatusParams(params, "params"));
    return nlohmann::json(contract::InspectorMovieStatusResult{movieWire(service->movieStatus())});
  });
  router.add("inspector", contract::INSPECTOR_MOVIE_SAVE_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorMovieSaveParams(params, "params");
    return nlohmann::json(contract::InspectorMovieSaveResult{movieWire(service->movieSave(parsed.file))});
  });
  router.add("inspector", contract::INSPECTOR_MOVIE_LOAD_REQUEST, [service](const nlohmann::json& params, const platform::CancellationToken&) {
    const auto parsed = contract::parseInspectorMovieLoadParams(params, "params");
    return nlohmann::json(contract::InspectorMovieLoadResult{movieWire(service->movieLoad(parsed.file))});
  });
}

}  // namespace ember::requests::inspector
