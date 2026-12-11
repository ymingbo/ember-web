/*
 * ------------------------------------------------------------------------
 * 名称：states.cpp
 * 说明：即时存档模块的登记：创建存档文件读写与存档服务，登记 states.* 请求。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "bootstrap/modules/states.hpp"

#include <memory>

#include "contracts/output/debug-file-writer.hpp"
#include "contracts/runtime/runtime-service.hpp"
#include "contracts/states/state-service.hpp"
#include "infra/states/disk-state-files.hpp"
#include "logic/states/local-state-service.hpp"
#include "requests/states/states-requests.hpp"

namespace ember::bootstrap {

void registerStates(ModuleRegistry& registry) {
  auto runtime = registry.services.require<contracts::runtime::RuntimeService>();
  auto debugFiles = registry.services.require<contracts::output::DebugFileWriter>();
  auto files = std::make_shared<infra::states::DiskStateFiles>(registry.userDataPath);
  auto service = std::make_shared<logic::states::LocalStateService>(std::move(runtime), std::move(files), std::move(debugFiles), registry.events);
  registry.services.provide<contracts::states::StateService>(service);
  requests::states::addStatesRequests(registry.requests, service);
}

}  // namespace ember::bootstrap
