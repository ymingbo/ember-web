/*
 * ------------------------------------------------------------------------
 * 名称：json-movie-codec.cpp
 * 说明：录像文件编码与解码的 JSON 实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：无。
 * ------------------------------------------------------------------------
 */

#include "infra/inspector/json-movie-codec.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <variant>

#include "contracts/inspector/inspector-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::inspector {

namespace rt = contracts::runtime;
namespace hw = contracts::hardware;
using nlohmann::json;

namespace {

constexpr const char* FORMAT_NAME = "ember-movie";
constexpr int FORMAT_VERSION = 1;

[[noreturn]] void invalid(const std::string& reason) { throw shared::CoreError(contracts::inspector::ERROR_INVALID_MOVIE, "录像文件不合格：" + reason); }

const char* mouseKindName(hw::MouseKind kind) {
  switch (kind) {
    case hw::MouseKind::Move: return "move";
    case hw::MouseKind::Down: return "down";
    case hw::MouseKind::Up: return "up";
    case hw::MouseKind::Wheel: return "wheel";
    case hw::MouseKind::Leave: return "leave";
  }
  return "move";
}

hw::MouseKind mouseKindOf(const std::string& name) {
  if (name == "move") return hw::MouseKind::Move;
  if (name == "down") return hw::MouseKind::Down;
  if (name == "up") return hw::MouseKind::Up;
  if (name == "wheel") return hw::MouseKind::Wheel;
  if (name == "leave") return hw::MouseKind::Leave;
  invalid("鼠标事件的 action 不认识：" + name);
}

json encodeEvent(const rt::MovieEvent& event) {
  json item{{"f", event.frame}};
  if (event.pad) {
    item["kind"] = "pad";
    item["port"] = event.port;
    item["buttons"] = event.buttons;
  } else if (const auto* key = std::get_if<hw::KeyInput>(&event.input)) {
    item["kind"] = "key";
    item["code"] = key->code;
    item["down"] = key->down;
  } else if (const auto* mouse = std::get_if<hw::MouseInput>(&event.input)) {
    item["kind"] = "mouse";
    item["action"] = mouseKindName(mouse->kind);
    item["x"] = mouse->x;
    item["y"] = mouse->y;
    item["dx"] = mouse->dx;
    item["dy"] = mouse->dy;
    item["buttons"] = mouse->buttons;
    item["wheel"] = mouse->wheel;
  } else if (const auto* pad = std::get_if<hw::GamepadInput>(&event.input)) {
    item["kind"] = "gamepad";
    item["index"] = pad->index;
    item["connected"] = pad->connected;
    item["buttons"] = pad->buttons;
    item["axes"] = pad->axes;
    item["id"] = pad->id;
  }
  return item;
}

rt::MovieEvent decodeEvent(const json& item) {
  if (!item.is_object()) invalid("events 里的每一项都要是对象");
  rt::MovieEvent event;
  if (!item.contains("f") || !item["f"].is_number_unsigned()) invalid("每条记录都要有非负整数 f（帧号）");
  event.frame = item["f"].get<std::uint64_t>();
  const std::string kind = item.value("kind", std::string());
  if (kind == "pad") {
    if (!item.contains("port") || !item["port"].is_number_unsigned() || !item.contains("buttons") || !item["buttons"].is_number_unsigned()) invalid("pad 记录要有 port 与 buttons");
    const auto port = item["port"].get<std::uint64_t>();
    const auto buttons = item["buttons"].get<std::uint64_t>();
    if (port > 7 || buttons > 255) invalid("pad 记录的 port 要在 0 到 7，buttons 要在 0 到 255");
    event.pad = true;
    event.port = static_cast<unsigned>(port);
    event.buttons = static_cast<std::uint8_t>(buttons);
  } else if (kind == "key") {
    if (!item.contains("code") || !item["code"].is_string() || !item.contains("down") || !item["down"].is_boolean()) invalid("key 记录要有 code 与 down");
    event.input = hw::KeyInput{item["code"].get<std::string>(), item["down"].get<bool>()};
  } else if (kind == "mouse") {
    hw::MouseInput mouse;
    mouse.kind = mouseKindOf(item.value("action", std::string()));
    mouse.x = item.value("x", 0.0);
    mouse.y = item.value("y", 0.0);
    mouse.dx = item.value("dx", 0.0);
    mouse.dy = item.value("dy", 0.0);
    mouse.buttons = static_cast<std::uint8_t>(std::min<std::uint64_t>(item.value("buttons", 0ULL), 255));
    mouse.wheel = item.value("wheel", 0.0);
    event.input = mouse;
  } else if (kind == "gamepad") {
    hw::GamepadInput pad;
    pad.index = static_cast<std::uint8_t>(std::min<std::uint64_t>(item.value("index", 0ULL), 255));
    pad.connected = item.value("connected", false);
    if (item.contains("buttons")) pad.buttons = item["buttons"].get<std::vector<bool>>();
    if (item.contains("axes")) pad.axes = item["axes"].get<std::vector<double>>();
    pad.id = item.value("id", std::string());
    event.input = std::move(pad);
  } else {
    invalid("记录的 kind 不认识：" + kind);
  }
  return event;
}

}  // namespace

std::vector<std::uint8_t> JsonMovieCodec::encode(const rt::MovieData& movie) const {
  json events = json::array();
  for (const rt::MovieEvent& event : movie.events) events.push_back(encodeEvent(event));
  const json root{{"format", FORMAT_NAME}, {"version", FORMAT_VERSION}, {"frames", movie.frames}, {"events", std::move(events)}};
  const std::string text = root.dump(1);
  return std::vector<std::uint8_t>(text.begin(), text.end());
}

rt::MovieData JsonMovieCodec::decode(std::span<const std::uint8_t> bytes) const {
  json root;
  try {
    root = json::parse(bytes.begin(), bytes.end());
  } catch (const json::exception&) {
    invalid("不是 JSON 文本");
  }
  if (!root.is_object()) invalid("不是 Ember 录像文件");
  const auto format = root.find("format");
  if (format == root.end() || !format->is_string() || format->get<std::string>() != FORMAT_NAME) invalid("不是 Ember 录像文件");
  const auto version = root.find("version");
  if (version == root.end() || !version->is_number_integer() || version->get<int>() != FORMAT_VERSION) invalid("不认识的版本");
  if (!root.contains("frames") || !root["frames"].is_number_unsigned() || !root.contains("events") || !root["events"].is_array()) invalid("要有非负整数 frames 与数组 events");
  rt::MovieData movie;
  movie.frames = root["frames"].get<std::uint64_t>();
  if (root["events"].size() > rt::MOVIE_MAX_EVENTS) invalid("记录数超过上限");
  try {
    for (const json& item : root["events"]) movie.events.push_back(decodeEvent(item));
  } catch (const json::exception&) {
    invalid("记录里有类型不对的字段");
  }
  std::stable_sort(movie.events.begin(), movie.events.end(), [](const rt::MovieEvent& left, const rt::MovieEvent& right) { return left.frame < right.frame; });
  return movie;
}

}  // namespace ember::infra::inspector
