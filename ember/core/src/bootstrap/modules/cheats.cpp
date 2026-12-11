/*
 * ------------------------------------------------------------------------
 * 名称：cheats.cpp
 * 说明：金手指模块的登记：登记总开关设置项，创建金手指服务，登记 cheats.* 请求。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "bootstrap/modules/cheats.hpp"

#include <memory>
#include <string>
#include <variant>

#include "contracts/cheats/cheat-service.hpp"
#include "contracts/cheats/cheat-settings.hpp"
#include "contracts/inspector/inspector-service.hpp"
#include "contracts/preferences/preference-service.hpp"
#include "contracts/runtime/runtime-service.hpp"
#include "infra/cheats/disk-cheat-store.hpp"
#include "infra/cheats/json-cheat-codec.hpp"
#include "logic/cheats/local-cheat-service.hpp"
#include "requests/cheats/cheats-requests.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::bootstrap {

using ::ember::i18n::trNoop;

namespace {

void registerCheatSettings(contracts::preferences::PreferenceService& service) {
  namespace setting = contracts::cheats::setting;
  service.addGroup({std::string(setting::SETTING_GROUP), trNoop("金手指")});
  service.addSetting({.id = std::string(setting::SETTING_ENABLED),
                      .group = std::string(setting::SETTING_GROUP),
                      .label = trNoop("启用金手指"),
                      .description = trNoop("关闭后，所有游戏的金手指都不起作用；已添加的金手指和它们各自的启用状态保持不变。也可以在“机器”菜单里随时开关。"),
                      .kind = contracts::preferences::SettingKind::Switch,
                      .defaultValue = true});
}

}  // namespace

void registerCheats(ModuleRegistry& registry) {
  auto preferences = registry.services.require<contracts::preferences::PreferenceService>();
  registerCheatSettings(*preferences);
  const auto isOn = [](const contracts::preferences::SettingValue& value) { return std::get_if<bool>(&value) != nullptr && std::get<bool>(value); };
  const std::string enabledId(contracts::cheats::setting::SETTING_ENABLED);

  auto runtime = registry.services.require<contracts::runtime::RuntimeService>();
  auto inspector = registry.services.require<contracts::inspector::InspectorService>();
  auto store = std::make_shared<infra::cheats::DiskCheatStore>(registry.userDataPath / "config" / "cheats");
  auto codec = std::make_shared<infra::cheats::JsonCheatCodec>();
  auto service = std::make_shared<logic::cheats::LocalCheatService>(std::move(runtime), std::move(inspector), std::move(store), std::move(codec), registry.events, isOn(preferences->value(enabledId)));
  preferences->subscribe([service, isOn, enabledId](const std::string& id, const contracts::preferences::SettingValue& value) {
    if (id == enabledId) service->setEnabled(isOn(value));
  });
  registry.services.provide<contracts::cheats::CheatService>(service);
  requests::cheats::addCheatsRequests(registry.requests, service);
}

}  // namespace ember::bootstrap
