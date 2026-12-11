/*
 * ------------------------------------------------------------------------
 * 名称：debug.cpp
 * 说明：调试服务模块的登记：登记设置项，创建宿主并按配置启动，登记 debug.* 请求，旁听核心事件，核心停止时关闭服务。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：配置来自首选项（debug.enabled、debug.port），启动参数 --debug-port 指定时强制开启并覆盖端口，不写入首选项；
 *       端点文件写在用户数据目录的 run/debug-endpoint.json，里面有地址，供命令行与 Copilot 的工具自动连接。
 * ------------------------------------------------------------------------
 */

#include "bootstrap/modules/debug.hpp"

#include <memory>
#include <string>
#include <variant>

#include "contracts/debug/generated/openrpc.hpp"
#include "contracts/output/screenshot-service.hpp"
#include "infra/debug/debug-host.hpp"
#include "requests/debug/debug-requests.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::bootstrap {

using ::ember::i18n::trNoop;

using ::ember::i18n::tr;

namespace api = contracts::preferences;

namespace {

bool boolOf(const api::SettingValue& value) {
  const auto* flag = std::get_if<bool>(&value);
  return flag != nullptr && *flag;
}

std::int64_t integerOf(const api::SettingValue& value) {
  const auto* number = std::get_if<std::int64_t>(&value);
  return number == nullptr ? DEFAULT_DEBUG_PORT : *number;
}

}  // namespace

void registerDebugSettings(api::PreferenceService& service) {
  service.addGroup({"debug", trNoop("调试服务")});
  service.addSetting({.id = SETTING_DEBUG_ENABLED,
                      .group = "debug",
                      .label = trNoop("启用调试服务"),
                      .description = trNoop("开启后只监听本机（127.0.0.1），本机的其他程序可以连接并读写模拟器的内存与状态；只在需要时开启。"),
                      .kind = api::SettingKind::Switch,
                      .defaultValue = false});
  service.addSetting({.id = SETTING_DEBUG_PORT,
                      .group = "debug",
                      .label = trNoop("端口"),
                      .description = trNoop("修改后立即重新监听。"),
                      .kind = api::SettingKind::Integer,
                      .minimum = 1024,
                      .maximum = 65535,
                      .defaultValue = std::int64_t{DEFAULT_DEBUG_PORT}});
  service.addSetting({.id = contracts::output::SETTING_DEBUG_OUTPUT_DIRECTORY,
                      .group = "debug",
                      .label = trNoop("输出目录"),
                      .description = trNoop("调试工具保存截图等文件的位置；留空使用数据目录下的 debug-output。"),
                      .kind = api::SettingKind::Text,
                      .maxLength = 260,
                      .picker = "directory",
                      .defaultValue = std::string()});
}

void registerDebug(ModuleRegistry& registry) {
  auto preferences = registry.services.require<api::PreferenceService>();
  registerDebugSettings(*preferences);

  auto discovery = std::make_shared<const nlohmann::json>(nlohmann::json::parse(contracts::debug::openRpcDocument(), nullptr, false));
  if (discovery->is_discarded()) discovery = nullptr;

  platform::RequestRouter* router = &registry.requests;
  infra::debug::DebugHostOptions options;
  options.endpointFile = registry.userDataPath / "run" / "debug-endpoint.json";
  options.coreVersion = registry.coreVersion;
  options.appVersion = registry.appVersion;
  auto host = std::make_shared<infra::debug::DebugHost>(
      std::move(options),
      [router](std::string_view name, const nlohmann::json& params, const platform::CancellationToken& token) {
        // 调试服务的连接固定用英语，不随界面语言变（给开发者与 AI 用，要稳定）
        const ::ember::i18n::ScopedLanguage english(::ember::i18n::Language::En);
        return router->dispatch(name, params, token);
      },
      discovery, registry.events, registry.errors);
  registry.services.provide<contracts::debug::DebugService>(host);
  requests::debug::addDebugRequests(registry.requests, host);
  registry.eventSource->subscribe([host](const std::string& name, const nlohmann::json& data) { host->publishEvent(name, data); });

  const auto forcedPort = registry.debugPort;
  const auto applyConfig = [preferences, host, forcedPort] {
    infra::debug::DebugConfig config;
    config.enabled = forcedPort.has_value() || boolOf(preferences->value(SETTING_DEBUG_ENABLED));
    config.port = forcedPort.value_or(static_cast<std::uint16_t>(integerOf(preferences->value(SETTING_DEBUG_PORT))));
    host->apply(config);
  };
  preferences->subscribe([applyConfig](const std::string& id, const api::SettingValue&) {
    if (id.starts_with("debug.") && id != contracts::output::SETTING_DEBUG_OUTPUT_DIRECTORY) applyConfig();
  });
  applyConfig();
  registry.stopHandlers.push_back([host] { host->shutdown(); });
}

}  // namespace ember::bootstrap
