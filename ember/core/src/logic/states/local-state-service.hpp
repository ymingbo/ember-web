/*
 * ------------------------------------------------------------------------
 * 名称：local-state-service.hpp
 * 说明：即时存档服务的实现：从运行服务导出与恢复主机状态，
 *       加上文件头（机型与卡带的标识、时间、帧号）存成槽文件或用户选定的文件。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：机型与卡带的标识取自运行状态（机型加卡带的 crc32All，
 *       整机机型用 ROM 版本）；读档前核对标识，对不上返回 states.mismatch，
 *       不会把别的机型的存档塞进主机。运行服务的错误码转成 states 的。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <memory>
#include <string>

#include "contracts/output/debug-file-writer.hpp"
#include "contracts/runtime/runtime-service.hpp"
#include "contracts/states/state-files.hpp"
#include "contracts/states/state-service.hpp"
#include "platform/events/event-sink.hpp"

namespace ember::logic::states {

/** 即时存档服务。 */
class LocalStateService final : public contracts::states::StateService {
 public:
  LocalStateService(std::shared_ptr<contracts::runtime::RuntimeService> runtime, std::shared_ptr<contracts::states::StateFiles> files, std::shared_ptr<contracts::output::DebugFileWriter> debugFiles, std::shared_ptr<platform::EventSink> events);

  contracts::states::SlotListing slots() override;
  contracts::states::SlotRecord saveSlot(int slot) override;
  void loadSlot(int slot) override;
  void saveFile(const std::string& path) override;
  void loadFile(const std::string& path) override;
  contracts::states::ExportReport exportToOutput(const std::string& fileName) override;
  void importFromOutput(const std::string& fileName) override;

 private:
  /** 现在这台主机的标识；没有主机时抛出 states.noMachine。 */
  [[nodiscard]] std::string identity() const;
  /** 导出状态并编码成文件内容；主机没有通电或不支持时抛出 states 的错误码。 */
  [[nodiscard]] std::vector<std::uint8_t> encodeCurrent(std::uint64_t& savedAt, std::uint64_t& frame);
  /** 核对文件内容并恢复到主机。 */
  void restore(const std::vector<std::uint8_t>& bytes);
  /** 执行动作，把运行服务与输出的错误码转成 states 的。 */
  static void translateErrors(const std::function<void()>& action);
  /** 槽号合格检查。 */
  static void checkSlot(int slot);

  std::shared_ptr<contracts::runtime::RuntimeService> runtime_;
  std::shared_ptr<contracts::states::StateFiles> files_;
  std::shared_ptr<contracts::output::DebugFileWriter> debugFiles_;
  std::shared_ptr<platform::EventSink> events_;
};

}  // namespace ember::logic::states
