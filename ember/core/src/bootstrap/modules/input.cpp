/*
 * ------------------------------------------------------------------------
 * 名称：input.cpp
 * 说明：输入注入模块的登记：创建输入注入服务，登记 input.* 请求。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * ------------------------------------------------------------------------
 */

#include "bootstrap/modules/input.hpp"

#include <memory>
#include <string>
#include <variant>

#include "contracts/input/generated/input.hpp"
#include "contracts/input/input-binding-service.hpp"
#include "contracts/input/input-service.hpp"
#include "contracts/input/input-settings.hpp"
#include "contracts/preferences/preference-service.hpp"
#include "contracts/runtime/runtime-service.hpp"
#include "contracts/runtime/runtime-settings.hpp"
#include "infra/input/input-binding-registry.hpp"
#include "logic/input/local-input-service.hpp"
#include "logic/input/pad-input-router.hpp"
#include "logic/input/text-typist.hpp"
#include "requests/input/input-requests.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::bootstrap {

using ::ember::i18n::trNoop;

using ::ember::i18n::tr;

namespace {

void registerInputSettings(contracts::preferences::PreferenceService& service) {
  namespace setting = contracts::input::setting;
  service.addGroup({std::string(setting::SETTING_GROUP), trNoop("输入")});
  service.addSetting({.id = std::string(setting::SETTING_CAPTURE_MOUSE),
                      .group = std::string(setting::SETTING_GROUP),
                      .label = trNoop("点击画面捕获鼠标"),
                      .description = trNoop("开启后，带鼠标的机器点击画面会捕获鼠标：指针隐藏，鼠标移动以相对位移送给学习机，双击鼠标右键退出捕获；捕获后机器画面上没有鼠标光标的程序（如 DOS、游戏）会自动退出捕获；关闭时指针停在画面上。手柄的键位在“设置”菜单的“手柄设置”里设置。"),
                      .kind = contracts::preferences::SettingKind::Switch,
                      .defaultValue = true});
}

}  // namespace

void registerInput(ModuleRegistry& registry) {
  auto preferences = registry.services.require<contracts::preferences::PreferenceService>();
  registerInputSettings(*preferences);
  auto runtime = registry.services.require<contracts::runtime::RuntimeService>();
  const auto isOn = [](const contracts::preferences::SettingValue& value) { return std::get_if<bool>(&value) != nullptr && std::get<bool>(value); };
  // 开机与复位后遮黑最初的几帧：这里同时取用首选项与运行服务，运行模块不能反过来依赖首选项（会形成模块循环）。
  preferences->addSetting({.id = std::string(contracts::runtime::setting::SETTING_HIDE_STARTUP_FRAMES),
                           .group = "display",
                           .label = trNoop("开机与复位后隐藏最初的画面"),
                           .description = trNoop("开启后，开机和复位后最初 12 帧显示为黑色，避免闪过灰色、绿色或花屏；只影响显示，不影响模拟和调试截图。"),
                           .kind = contracts::preferences::SettingKind::Switch,
                           .defaultValue = false});
  runtime->setHideStartupFrames(isOn(preferences->value(std::string(contracts::runtime::setting::SETTING_HIDE_STARTUP_FRAMES))));
  preferences->subscribe([runtime, isOn](const std::string& id, const contracts::preferences::SettingValue& value) {
    if (id == contracts::runtime::setting::SETTING_HIDE_STARTUP_FRAMES) runtime->setHideStartupFrames(isOn(value));
  });
  // 手柄绑定：服务保存绑定，路由器作为运行服务的输入钩子，把手柄与键盘按键换成手柄口的按键。
  infra::input::InputBindingRegistryOptions bindingOptions;
  bindingOptions.file = registry.userDataPath / "config" / "input-bindings.json";
  bindingOptions.events = registry.events;
  bindingOptions.errors = registry.errors;
  auto bindings = std::make_shared<infra::input::InputBindingRegistry>(std::move(bindingOptions));
  registry.services.provide<contracts::input::InputBindingService>(bindings);
  // 文字输入器由输入钩子每帧推进，输入服务负责开始与停止，结束时发事件。
  auto typist = std::make_shared<logic::input::TextTypist>([events = registry.events](const logic::input::TypingReport& report) {
    contracts::input::InputTypingFinishedData data;
    data.typed = static_cast<std::int64_t>(report.typed);
    data.skipped = static_cast<std::int64_t>(report.skipped);
    data.aborted = report.aborted;
    events->publish(contracts::input::INPUT_TYPING_FINISHED_EVENT, nlohmann::json(data));
  });
  runtime->setInputHook(std::make_shared<logic::input::PadInputRouter>(bindings, typist));
  auto service = std::make_shared<logic::input::LocalInputService>(std::move(runtime), registry.events, typist);
  registry.services.provide<contracts::input::InputService>(service);
  requests::input::addInputRequests(registry.requests, service, bindings);
}

}  // namespace ember::bootstrap
