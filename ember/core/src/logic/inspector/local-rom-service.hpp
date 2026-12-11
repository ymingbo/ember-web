/*
 * ------------------------------------------------------------------------
 * 名称：local-rom-service.hpp
 * 说明：ROM 改写服务的实现：经运行服务在模拟线程上改写卡带 ROM，
 *       记着刚载入时的内容用来还原与生成补丁。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：刚载入时的内容在第一次用到本服务时记下，换卡带（主机序号变了）后重新记；改动只在内存里。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <functional>
#include <map>
#include <memory>

#include "contracts/inspector/rom-service.hpp"
#include "contracts/output/debug-file-writer.hpp"
#include "contracts/runtime/runtime-service.hpp"

namespace ember::logic::inspector {

/** ROM 改写服务。 */
class LocalRomService final : public contracts::inspector::RomService {
 public:
  LocalRomService(std::shared_ptr<contracts::runtime::RuntimeService> runtime, std::shared_ptr<contracts::output::DebugFileWriter> files);

  contracts::inspector::RomReport status() override;
  contracts::inspector::RomReport write(const std::string& space, std::uint32_t address, std::span<const std::uint8_t> bytes) override;
  contracts::inspector::RomReport writeFile(const std::string& space, std::uint32_t address, const std::string& fileName) override;
  contracts::inspector::RomReport revert(const std::optional<std::string>& space) override;
  contracts::inspector::RomReport saveNes(const std::string& fileName) override;
  contracts::inspector::RomReport createPatch(const std::string& fileName, const std::string& format) override;
  contracts::inspector::RomReport applyPatch(const std::string& fileName) override;
  contracts::inspector::RomDisassemblyReport disassemble(const std::string& fileName, const std::string& cdlFile, std::uint32_t org, std::uint32_t bankSize, std::optional<std::uint32_t> lastBankOrg) override;

 private:
  /** 刚载入时的 ROM 内容。 */
  struct Baseline {
    bool valid{false};
    std::uint64_t serial{0};
    /** 存储区标识 → 内容。 */
    std::map<std::string, std::vector<std::uint8_t>> bytes;
  };

  /** 在模拟线程上执行 action，把运行与输出的错误码换成 inspector 的。 */
  void inspect(const std::function<void(contracts::runtime::DebugContext&)>& action);
  /** 执行 action（读写调试输出文件等），把输出的错误码换成 inspector 的。 */
  static void translateErrors(const std::function<void()>& action);

  std::shared_ptr<contracts::runtime::RuntimeService> runtime_;
  std::shared_ptr<contracts::output::DebugFileWriter> files_;
  /** 只在模拟线程的回调里读写。 */
  Baseline baseline_;
};

}  // namespace ember::logic::inspector
