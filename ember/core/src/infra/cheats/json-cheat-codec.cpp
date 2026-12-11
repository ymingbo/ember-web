/*
 * ------------------------------------------------------------------------
 * 名称：json-cheat-codec.cpp
 * 说明：金手指文件编码与解码的 JSON 实现，见 json-cheat-codec.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "infra/cheats/json-cheat-codec.hpp"

#include <nlohmann/json.hpp>

namespace ember::infra::cheats {

namespace api = contracts::cheats;
using nlohmann::json;

namespace {

constexpr const char* FORMAT_NAME = "ember-cheats";
constexpr int FORMAT_VERSION = 1;

/** 字段是不是在 [low, high] 里的整数。 */
bool integerIn(const json& item, const char* key, std::uint64_t low, std::uint64_t high) {
  const auto found = item.find(key);
  return found != item.end() && found->is_number_unsigned() && found->get<std::uint64_t>() >= low && found->get<std::uint64_t>() <= high;
}

/** 一项解码；类型对不上时返回空。 */
std::optional<api::CheatEntry> decodeItem(const json& item) {
  if (!item.is_object()) return std::nullopt;
  api::CheatEntry entry;
  if (!item.contains("kind") || !item["kind"].is_string()) return std::nullopt;
  const std::string kind = item["kind"].get<std::string>();
  if (kind == "freeze") entry.spec.kind = api::CheatKind::Freeze;
  else if (kind == "patch") entry.spec.kind = api::CheatKind::Patch;
  else return std::nullopt;
  if (!integerIn(item, "address", 0, 0xFFFF) || !integerIn(item, "value", 0, 0xFFFFFFFFULL)) return std::nullopt;
  entry.spec.address = static_cast<std::uint16_t>(item["address"].get<std::uint64_t>());
  entry.spec.value = static_cast<std::uint32_t>(item["value"].get<std::uint64_t>());
  if (item.contains("width")) {
    if (!integerIn(item, "width", 1, 4)) return std::nullopt;
    entry.spec.width = static_cast<unsigned>(item["width"].get<std::uint64_t>());
  }
  if (item.contains("compare")) {
    if (!integerIn(item, "compare", 0, 0xFF)) return std::nullopt;
    entry.spec.compare = static_cast<std::uint8_t>(item["compare"].get<std::uint64_t>());
  }
  if (item.contains("name")) {
    if (!item["name"].is_string()) return std::nullopt;
    entry.spec.name = item["name"].get<std::string>();
  }
  if (item.contains("code")) {
    if (!item["code"].is_string()) return std::nullopt;
    entry.spec.code = item["code"].get<std::string>();
  }
  if (item.contains("enabled")) {
    if (!item["enabled"].is_boolean()) return std::nullopt;
    entry.enabled = item["enabled"].get<bool>();
  }
  return entry;
}

}  // namespace

std::string JsonCheatCodec::encode(const std::vector<api::CheatEntry>& cheats) const {
  json items = json::array();
  for (const api::CheatEntry& entry : cheats) {
    json item{{"kind", entry.spec.kind == api::CheatKind::Patch ? "patch" : "freeze"}, {"address", entry.spec.address}, {"value", entry.spec.value}, {"width", entry.spec.width}};
    if (entry.spec.compare.has_value()) item["compare"] = *entry.spec.compare;
    if (!entry.spec.name.empty()) item["name"] = entry.spec.name;
    if (!entry.spec.code.empty()) item["code"] = entry.spec.code;
    item["enabled"] = entry.enabled;
    items.push_back(std::move(item));
  }
  const json root{{"format", FORMAT_NAME}, {"version", FORMAT_VERSION}, {"cheats", std::move(items)}};
  return root.dump(1);
}

std::optional<api::DecodedCheatFile> JsonCheatCodec::decode(const std::string& text) const {
  json root;
  try {
    // 记事本等工具存的文件可能带 UTF-8 的文件头标记。
    const std::size_t skip = text.starts_with("\xEF\xBB\xBF") ? 3 : 0;
    root = json::parse(text.begin() + static_cast<std::ptrdiff_t>(skip), text.end());
  } catch (const json::exception&) {
    return std::nullopt;
  }
  if (!root.is_object()) return std::nullopt;
  const auto format = root.find("format");
  const auto version = root.find("version");
  if (format == root.end() || !format->is_string() || format->get<std::string>() != FORMAT_NAME) return std::nullopt;
  if (version == root.end() || !version->is_number_integer() || version->get<int>() != FORMAT_VERSION) return std::nullopt;
  const auto items = root.find("cheats");
  if (items == root.end() || !items->is_array()) return std::nullopt;
  api::DecodedCheatFile file;
  for (const json& item : *items) {
    if (auto entry = decodeItem(item)) file.cheats.push_back(std::move(*entry));
    else ++file.skipped;
  }
  return file;
}

}  // namespace ember::infra::cheats
