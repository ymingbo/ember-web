/*
 * ------------------------------------------------------------------------
 * 名称：inspector-service.hpp
 * 说明：inspector 契约：检查器服务：列出内存空间、读写内存、解析总线地址、读写模块状态。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：可在任意线程调用，实际访问由模拟线程完成；错误码见 inspector-error.hpp。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "contracts/hardware/machine-debugger.hpp"
#include "shared/memory-search/memory-search.hpp"

namespace ember::contracts::inspector {

/** 一个模块的状态。 */
struct StateReport {
  std::string module;
  bool writable{false};
  std::vector<hardware::StateField> fields;
};

/** 一个监视中的状态项。 */
struct WatchEntry {
  /** 状态路径：<模块>.<状态项>。 */
  std::string path;
  std::int64_t value{0};
};

/** 一个时刻的完整快照。 */
struct SnapshotReport {
  /** 自上电以来的 CPU 周期数。 */
  std::uint64_t cycles{0};
  std::vector<StateReport> states;
  std::vector<hardware::Breakpoint> breakpoints;
  std::vector<WatchEntry> watches;
};

/** 一项记录的结果。 */
struct RecordingReport {
  /** 保存的文件的完整路径。 */
  std::string file;
  /** 写入的行数。 */
  std::size_t lines{0};
  /** 因为行数满了而少记了。 */
  bool truncated{false};
};

/** 代码与数据标记的统计。 */
struct CdlReport {
  /** 保存的文件的完整路径；没有保存时为空。 */
  std::string file;
  /** PRG-ROM 的字节数。 */
  std::size_t size{0};
  std::size_t codeBytes{0};
  std::size_t dataBytes{0};
};

/** 内存搜索的比较方式、范围与数值格式、状态与结果，类型定义在 shared，金手指模块共用。 */
using SearchCompare = shared::search::SearchCompare;
using SearchOptions = shared::search::SearchOptions;
using SearchProgress = shared::search::SearchProgress;
using SearchHit = shared::search::SearchHit;

/** 符合条件的地址列表。 */
struct SearchListing {
  SearchProgress status;
  std::vector<SearchHit> matches;
};

/** 字节序列查找的结果。 */
struct FindReport {
  /** 匹配的总个数。 */
  std::uint64_t total{0};
  /** 匹配的起始地址，按地址升序，最多 limit 个。 */
  std::vector<std::uint32_t> addresses;
};

/** 内存转储到文件的结果。 */
struct DumpReport {
  /** 文件的完整路径。 */
  std::string file;
  /** 写入的字节数。 */
  std::size_t size{0};
};

/** 符号表里的一个符号（CPU 总线上的地址与名字）。 */
struct SymbolInfo {
  std::string name;
  std::uint32_t address{0};
};

/** 一个地址解析到的符号：名字，以及地址比符号多出的偏移（0 表示正好是这个符号）。 */
struct SymbolMatch {
  std::uint32_t address{0};
  std::string name;
  std::uint32_t offset{0};
};

/** 按名字查找符号的结果。 */
struct SymbolFindReport {
  /** 符合的总个数。 */
  std::uint64_t total{0};
  /** 符合的符号，按地址升序，最多 limit 个。 */
  std::vector<SymbolInfo> symbols;
};

/** 地址映射里的一段：连续的、落在同一块存储区或同一个设备里的地址。 */
struct MemoryMapEntry {
  std::uint32_t first{0};
  std::uint32_t last{0};
  /** 种类：ram、rom、register、none。 */
  std::string kind;
  /** 所在的存储区或芯片；没有时为空。 */
  std::string region;
  /** first 在存储区里的偏移；没有时为 0。 */
  std::size_t offset{0};
  std::string description;
};

/** 一个表达式的求值结果。 */
struct EvaluationResult {
  std::string expression;
  /** 求得的值；失败时为空。 */
  std::optional<std::int64_t> value;
  /** 失败的原因；成功时为空。 */
  std::string error;
};

/** 声音录制的结果。 */
struct AudioRecordingReport {
  /** WAV 文件的完整路径。 */
  std::string file;
  std::uint32_t sampleRate{0};
  /** 录下的采样数（单声道）。 */
  std::uint64_t samples{0};
  /** 因为录满了最长时间而少记了。 */
  bool truncated{false};
};

/** 录像的现状（字段含义见 schema 里的 MovieInfo）。 */
struct MovieReport {
  /** idle、recording、playing。 */
  std::string mode{"idle"};
  std::uint64_t frame{0};
  std::uint64_t events{0};
  std::uint64_t frames{0};
  /** 内存里有没有录像。 */
  bool stored{false};
  /** movieSave 写出的文件的完整路径；其他操作为空。 */
  std::string file;
};

/** PPU 视图的参数。 */
struct PpuViewOptions {
  /** 视图：patternTables、nameTables、sprites、palette。 */
  std::string view;
  /** patternTables 用的调色板号（0 到 3 背景，4 到 7 精灵）。 */
  unsigned palette{0};
  /** 整数放大倍数；0 表示按视图自动选。 */
  unsigned scale{0};
  /** 给出时把 PNG 也存到调试输出目录下的这个文件。 */
  std::string file;
};

/** PPU 视图的结果。 */
struct PpuViewReport {
  std::uint32_t width{0};
  std::uint32_t height{0};
  /** 实际用的放大倍数。 */
  unsigned scale{1};
  /** PNG 字节。 */
  std::vector<std::uint8_t> png;
  /** 文字说明（精灵表、调色板内容）；没有时为空。 */
  std::string text;
  /** 保存后的完整路径；没有保存时为空。 */
  std::string file;
};

/** 检查器服务。 */
class InspectorService {
 public:
  virtual ~InspectorService() = default;

  /** 全部内存空间：主机自己的，加上卡带上的存储区（cart.<标识>）。 */
  virtual std::vector<hardware::MemorySpace> listSpaces() = 0;

  /** 无副作用地读一段内存。 */
  virtual std::vector<std::uint8_t> readMemory(const std::string& space, std::uint32_t address, std::uint32_t length) = 0;

  /** 写一段内存；返回写入的字节数。 */
  virtual std::size_t writeMemory(const std::string& space, std::uint32_t address, std::span<const std::uint8_t> bytes) = 0;

  /** 解析总线地址（space 为 cpu 或 ppu）。 */
  virtual hardware::AddressTarget resolve(const std::string& space, std::uint32_t address) = 0;

  /** 读状态；module 为空时返回全部模块。 */
  virtual std::vector<StateReport> getState(const std::optional<std::string>& module) = 0;

  /** 修改一个模块的状态，返回修改之后的状态。 */
  virtual StateReport setState(const std::string& module, std::span<const hardware::StateField> fields) = 0;

  /** 完整快照；module 为空时包含全部模块的状态。 */
  virtual SnapshotReport snapshot(const std::optional<std::string>& module) = 0;

  /** 监视一个状态项（取值变化时发 inspector.stateChanged），返回当前取值；已在监视时没有效果。 */
  virtual WatchEntry watch(const std::string& path) = 0;

  /** 取消监视；没有监视这个路径时抛出 inspector.noWatch。 */
  virtual void unwatch(const std::string& path) = 0;

  /** 从 address 起反汇编 count 条指令。 */
  virtual std::vector<hardware::DisassembledInstruction> disassemble(std::uint16_t address, std::uint32_t count) = 0;

  /**
   * 开始代码与数据标记，返回 PRG-ROM 的字节数（CdlReport::size）。
   * @throws shared::CoreError inspector.unsupported（卡带没有 PRG-ROM 存储区）、inspector.cdlActive。
   */
  virtual CdlReport startCdl() = 0;

  /** 停止标记并返回统计。@throws shared::CoreError inspector.noCdl。 */
  virtual CdlReport stopCdl() = 0;

  /**
   * 把标记写成调试输出目录下的文件；fileName 为空时用 prg.cdl。
   * @throws shared::CoreError inspector.noCdl、inspector.invalidFileName、inspector.fileFailed。
   */
  virtual CdlReport saveCdl(const std::string& fileName) = 0;

  /**
   * 开始跟踪或调用记录：内容记在内存里，stopRecording 时写成调试输出目录下的文件。
   * @param fileName 文件名；为空时按种类与编号生成。
   * @return 记录编号。
   * @throws shared::CoreError output.invalidFileName、inspector.recordingLimit。
   */
  virtual std::uint32_t startRecording(const hardware::RecorderSpec& spec, const std::string& fileName) = 0;

  /**
   * 结束记录并写文件。callLog 为 true 时只能结束调用记录，否则只能结束跟踪。
   * @throws shared::CoreError inspector.noRecording、output.fileFailed。
   */
  virtual RecordingReport stopRecording(std::uint32_t id, bool callLog) = 0;

  /**
   * 读一项正在进行的记录（跟踪或调用记录）的一段内容，不结束记录。
   * @param from 要读的第一行的行号。
   * @throws shared::CoreError inspector.noRecording。
   */
  virtual hardware::RecorderSlice readRecording(std::uint32_t id, std::uint64_t from, std::uint32_t maxLines) = 0;

  /**
   * 添加断点（CPU 总线上的地址，范围含两端）。
   * @param condition 条件表达式，空表示没有条件。
   * @throws shared::CoreError inspector.invalidBreakpoint、inspector.breakpointLimit、inspector.invalidCondition。
   */
  virtual hardware::Breakpoint addBreakpoint(hardware::BreakpointKind kind, std::uint16_t first, std::uint16_t last, const std::string& condition) = 0;

  /**
   * 修改断点的启用状态或条件，没有给出的项不变。
   * @throws shared::CoreError inspector.noBreakpoint、inspector.invalidCondition。
   */
  virtual hardware::Breakpoint updateBreakpoint(std::uint32_t id, std::optional<bool> enabled, const std::optional<std::string>& condition) = 0;

  /** 全部断点。 */
  virtual std::vector<hardware::Breakpoint> listBreakpoints() = 0;

  /** 删除一个断点；没有这个编号时抛出 inspector.noBreakpoint。 */
  virtual void removeBreakpoint(std::uint32_t id) = 0;

  /** 删除全部断点，返回删除的个数。 */
  virtual std::size_t clearBreakpoints() = 0;

  /** 调用栈，最里层的在前。 */
  virtual std::vector<hardware::CallFrame> callStack() = 0;

  /** 开始子程序统计（统计清零，已经在统计时重新开始）。 */
  virtual void startProfiler() = 0;

  /** 停止子程序统计并返回结果。@throws shared::CoreError inspector.noProfile。 */
  virtual hardware::ProfileReport stopProfiler() = 0;

  /** 子程序统计的当前结果，不停止统计。@throws shared::CoreError inspector.noProfile。 */
  virtual hardware::ProfileReport profile() = 0;

  /** 开始事件记录（已经在记录时重新开始）。 */
  virtual void startEventLog(std::uint32_t maxEvents) = 0;

  /** 停止事件记录。@throws shared::CoreError inspector.noEventLog。 */
  virtual void stopEventLog() = 0;

  /** 读事件记录的内容。@throws shared::CoreError inspector.noEventLog。 */
  virtual hardware::EventLogOutput eventLog(std::optional<std::uint64_t> fromFrame, std::uint32_t maxEvents) = 0;

  /** 64 个颜色号现在显示的颜色，每项 4 个字节 R、G、B、A。 */
  virtual std::vector<std::uint8_t> palette() = 0;

  /**
   * 开始一次内存搜索：读一份范围内的快照；
   * compare 不是 Any 时按给定的值筛一遍（只能用与值比较的方式）。
   * @throws shared::CoreError inspector.invalidSearch、inspector.searchLimit，以及读内存的错误码。
   */
  virtual SearchProgress searchStart(const SearchOptions& options, SearchCompare compare, std::optional<std::int64_t> value) = 0;

  /**
   * 重新读一份快照，按 compare 筛掉不符合的地址（与值比较，
   * 或与上一次的快照比较），再把这份快照当作“上一次”。
   * @throws shared::CoreError inspector.noSearch、inspector.invalidSearch。
   */
  virtual SearchProgress searchFilter(std::uint32_t id, SearchCompare compare, std::optional<std::int64_t> value) = 0;

  /**
   * 列出还符合条件的地址（按地址升序，从第 offset 个起最多 limit 个）；不读内存，
   * 值是最近一次筛选时读到的。@throws shared::CoreError inspector.noSearch。
   */
  virtual SearchListing searchList(std::uint32_t id, std::uint32_t offset, std::uint32_t limit) = 0;

  /** 结束一次搜索并释放它的快照。@throws shared::CoreError inspector.noSearch。 */
  virtual void searchClose(std::uint32_t id) = 0;

  /**
   * 在内存里找字节序列：pattern 里 mask 对应位为 1 的位必须相同（mask 为空表示全部位）。
   * @throws shared::CoreError inspector.invalidSearch，以及读内存的错误码。
   */
  virtual FindReport findMemory(const std::string& space, std::uint32_t address, std::uint32_t length, const std::vector<std::uint8_t>& pattern, const std::vector<std::uint8_t>& mask, std::uint32_t limit) = 0;

  /**
   * 把一段内存写成调试输出目录下的文件。@throws shared::CoreError inspector.invalidFileName、
   * inspector.fileFailed，以及读内存的错误码。
   */
  virtual DumpReport dumpMemory(const std::string& space, std::uint32_t address, std::uint32_t length, const std::string& fileName) = 0;

  /**
   * 把调试输出目录下的文件写进内存，返回写入的字节数。
   * @throws shared::CoreError inspector.invalidFileName、
   * inspector.fileNotFound，以及写内存的错误码。
   */
  virtual std::size_t loadMemory(const std::string& fileName, const std::string& space, std::uint32_t address) = 0;

  /** 开始访问记录（记录谁读写了范围里的地址）。@throws shared::CoreError inspector.unsupported。 */
  virtual void accessStart(const hardware::AccessLogSpec& spec) = 0;

  /** 停止访问记录。@throws shared::CoreError inspector.noAccessLog。 */
  virtual void accessStop() = 0;

  /** 访问记录的内容。@throws shared::CoreError inspector.noAccessLog。 */
  virtual hardware::AccessLogOutput accessGet() = 0;

  /** 求一批表达式的值（写法同断点条件）；某个表达式写错不影响其余的，错误记在对应的结果里。 */
  virtual std::vector<EvaluationResult> evaluate(const std::vector<std::string>& expressions) = 0;

  /**
   * 各声道现在的状态。
   * @throws shared::CoreError inspector.unsupported（这个主机没有可调试的声音芯片）。
   */
  virtual std::vector<hardware::AudioChannelState> audioChannels() = 0;

  /**
   * 设置被静音的声道（位 0 是第一个声道），返回设置之后的掩码。
   * @throws shared::CoreError inspector.unsupported。
   */
  virtual std::uint32_t audioMute(std::uint32_t mask) = 0;

  /**
   * 开始录机器输出的声音（最多 maxSeconds 秒）。
   * @throws shared::CoreError inspector.noCartridge、inspector.notPowered。
   */
  virtual void audioRecordStart(std::uint32_t maxSeconds) = 0;

  /**
   * 结束录音，写成调试输出目录下的 WAV 文件。@throws shared::CoreError inspector.noAudioRecording、
   * inspector.invalidFileName、inspector.fileFailed。
   */
  virtual AudioRecordingReport audioRecordStop(const std::string& fileName) = 0;

  /**
   * 把 PPU 的内容画成图像（PNG）。只支持 FC 结构的 PPU。
   * @throws shared::CoreError inspector.unsupported、inspector.invalidView，以及保存文件的错误码。
   */
  virtual PpuViewReport ppuView(const PpuViewOptions& options) = 0;

  /**
   * 换掉或追加符号表里的符号（符号表不属于某个主机，
   * 装入新卡带后仍然保留，直到 symbolsClear 或下一次换掉）。
   * @return 之后符号表里的符号总数。
   * @throws shared::CoreError inspector.symbolLimit。
   */
  virtual std::size_t symbolsLoad(std::vector<SymbolInfo> symbols, bool replace) = 0;

  /** 按名字查找符号（不分大小写，名字里含 query；query 为空时取全部）。 */
  virtual SymbolFindReport symbolsFind(const std::string& query, std::uint32_t limit) = 0;

  /**
   * 解析一批 CPU 地址：每个地址取不大于它的最近的符号，
   * 距离不超过 maxOffset；没有符号的地址不在结果里。
   */
  virtual std::vector<SymbolMatch> symbolsResolve(const std::vector<std::uint32_t>& addresses, std::uint32_t maxOffset) = 0;

  /** 清空符号表，返回清掉的个数。 */
  virtual std::size_t symbolsClear() = 0;

  /**
   * 地址映射：把 cpu 或 ppu 总线上 [address,
   * address+length) 按每 granularity 个地址采一个点解析，相邻的、同一块存储区里连续的点合成一段。
   * @throws shared::CoreError inspector.unknownSpace、
   *   inspector.outOfRange、inspector.invalidSearch（粒度或点数不合格）。
   */
  virtual std::vector<MemoryMapEntry> memoryMap(const std::string& space, std::uint32_t address, std::uint32_t length, std::uint32_t granularity) = 0;

  /**
   * 开始录输入；restart 为 true 时先硬复位。
   * @throws shared::CoreError inspector.noCartridge、inspector.notPowered。
   */
  virtual MovieReport movieRecord(bool restart) = 0;

  /**
   * 结束录制（录像保存到内存）或回放。
   * @throws shared::CoreError inspector.noMovie（没有在录制也没有在回放）。
   */
  virtual MovieReport movieStop() = 0;

  /**
   * 回放内存里的录像；restart 为 true 时先硬复位。
   * @throws shared::CoreError inspector.noCartridge、inspector.notPowered、inspector.noMovie。
   */
  virtual MovieReport moviePlay(bool restart) = 0;

  /** 录像的现状。 */
  virtual MovieReport movieStatus() = 0;

  /**
   * 把内存里的录像存成调试输出目录下的文件。@throws shared::CoreError inspector.noMovie、
   * inspector.invalidFileName、inspector.fileFailed。
   */
  virtual MovieReport movieSave(const std::string& fileName) = 0;

  /**
   * 读调试输出目录下的录像文件，替换内存里的录像。
   * @throws shared::CoreError inspector.invalidFileName、
   * inspector.fileNotFound、inspector.fileFailed、inspector.invalidMovie。
   */
  virtual MovieReport movieLoad(const std::string& fileName) = 0;
};

}  // namespace ember::contracts::inspector
