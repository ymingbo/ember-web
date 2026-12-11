/*
 * ------------------------------------------------------------------------
 * 名称：mcp-params.cpp
 * 说明：MCP 工具参数的读取与检查，见 mcp-params.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-params.hpp"

#include <algorithm>
#include <cmath>

#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

namespace {

/** 把 JSON 数字读成整数：整数，或值是整数的浮点数。 */
std::optional<std::int64_t> integerOf(const nlohmann::json& value) {
  if (value.is_number_unsigned()) {
    const auto number = value.get<std::uint64_t>();
    return number > static_cast<std::uint64_t>(INT64_MAX) ? std::nullopt : std::optional<std::int64_t>(static_cast<std::int64_t>(number));
  }
  if (value.is_number_integer()) return value.get<std::int64_t>();
  if (value.is_number_float()) {
    const double number = value.get<double>();
    if (std::isfinite(number) && number == std::floor(number) && std::fabs(number) <= static_cast<double>(MCP_MAX_SAFE_INTEGER)) return static_cast<std::int64_t>(number);
  }
  return std::nullopt;
}

/** 十六进制文字（可带 $ 或 0x 前缀）换成整数；位数超过 maxDigits 或有非十六进制字符时失败。 */
std::optional<std::uint32_t> parseHexAddress(std::string text, std::size_t maxDigits) {
  const auto notSpace = [](unsigned char c) { return c != ' ' && c != '\t' && c != '\r' && c != '\n'; };
  text.erase(text.begin(), std::ranges::find_if(text, notSpace));
  text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
  if (text.starts_with('$')) {
    text.erase(0, 1);
  } else if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    text.erase(0, 2);
  }
  if (text.empty() || text.size() > maxDigits) return std::nullopt;
  std::uint32_t number = 0;
  for (const char c : text) {
    std::uint32_t digit = 0;
    if (c >= '0' && c <= '9') digit = static_cast<std::uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') digit = static_cast<std::uint32_t>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') digit = static_cast<std::uint32_t>(c - 'A' + 10);
    else return std::nullopt;
    number = number * 16 + digit;
  }
  return number;
}

std::string joinNames(std::initializer_list<std::string_view> names) {
  std::string text;
  for (const auto name : names) {
    if (!text.empty()) text += "、";
    text += name;
  }
  return text;
}

}  // namespace

std::uint32_t mcpToAddress(const nlohmann::json& value, const std::string& name, std::uint32_t maxValue) {
  std::optional<std::int64_t> number;
  if (value.is_string()) {
    if (const auto parsed = parseHexAddress(value.get<std::string>(), maxValue > 0xFFFF ? 8 : 4)) number = *parsed;
  } else {
    number = integerOf(value);
  }
  if (!number || *number < 0 || *number > static_cast<std::int64_t>(maxValue)) {
    throw shared::SchemaError(name + " 必须是 " + (maxValue > 0xFFFF ? "32" : "16") + " 位地址（整数或十六进制文字，如 \"$C000\"）");
  }
  return static_cast<std::uint32_t>(*number);
}

const nlohmann::json* McpParams::find(const char* name) const {
  const auto it = arguments_.find(name);
  return it == arguments_.end() || it->is_null() ? nullptr : &*it;
}

std::string McpParams::requireString(const char* name) const {
  const auto* value = find(name);
  if (value == nullptr || !value->is_string() || value->get_ref<const std::string&>().empty()) throw shared::SchemaError(std::string("参数 ") + name + " 必须是非空字符串");
  return value->get<std::string>();
}

std::optional<std::string> McpParams::optionalString(const char* name) const {
  const auto* value = find(name);
  if (value == nullptr) return std::nullopt;
  if (!value->is_string()) throw shared::SchemaError(std::string("参数 ") + name + " 必须是字符串");
  return value->get<std::string>();
}

std::optional<std::int64_t> McpParams::optionalInteger(const char* name, std::int64_t min, std::int64_t max) const {
  const auto* value = find(name);
  if (value == nullptr) return std::nullopt;
  const auto number = integerOf(*value);
  if (!number || *number < min || *number > max) {
    throw shared::SchemaError(std::string("参数 ") + name + " 必须是 " + std::to_string(min) + " 到 " + std::to_string(max) + " 的整数");
  }
  return number;
}

bool McpParams::optionalBoolean(const char* name, bool fallback) const {
  const auto* value = find(name);
  if (value == nullptr) return fallback;
  if (!value->is_boolean()) throw shared::SchemaError(std::string("参数 ") + name + " 必须是布尔值");
  return value->get<bool>();
}

std::optional<std::string> McpParams::optionalEnum(const char* name, std::initializer_list<std::string_view> allowed) const {
  const auto* value = find(name);
  if (value == nullptr) return std::nullopt;
  if (!value->is_string() || std::ranges::find(allowed, std::string_view(value->get_ref<const std::string&>())) == allowed.end()) {
    throw shared::SchemaError(std::string("参数 ") + name + " 必须是 " + joinNames(allowed) + " 之一");
  }
  return value->get<std::string>();
}

std::string McpParams::enumOr(const char* name, std::initializer_list<std::string_view> allowed, std::string_view fallback) const {
  return optionalEnum(name, allowed).value_or(std::string(fallback));
}

std::optional<std::uint32_t> McpParams::optionalAddress(const char* name, std::uint32_t maxValue) const {
  const auto* value = find(name);
  if (value == nullptr) return std::nullopt;
  return mcpToAddress(*value, name, maxValue);
}

const nlohmann::json* McpParams::optionalArray(const char* name) const {
  const auto* value = find(name);
  if (value == nullptr) return nullptr;
  if (!value->is_array()) throw shared::SchemaError(std::string("参数 ") + name + " 必须是数组");
  return value;
}

}  // namespace ember::infra::debug
