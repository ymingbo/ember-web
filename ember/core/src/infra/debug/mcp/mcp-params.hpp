/*
 * ------------------------------------------------------------------------
 * 名称：mcp-params.hpp
 * 说明：MCP 工具参数的读取与检查：字符串、整数、布尔、枚举、地址与数组。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：参数没有给出（或为 null）时返回缺省；类型或范围不对时抛出 SchemaError，错误码是
 *       core.invalidParams；地址可以写成整数，
 *       也可以写成 "$C000"、"0xC000"、"C000" 这样的十六进制文字。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace ember::infra::debug {

/** 整数参数的缺省上限：JavaScript 能精确表示的最大整数。 */
inline constexpr std::int64_t MCP_MAX_SAFE_INTEGER = 9'007'199'254'740'991;

/** 把地址参数换成整数；失败时抛出 SchemaError。maxValue 是 0xFFFF 或 0xFFFFFFFF。 */
[[nodiscard]] std::uint32_t mcpToAddress(const nlohmann::json& value, const std::string& name, std::uint32_t maxValue = 0xFFFF);

/** 工具参数（一个 JSON 对象）的读取。 */
class McpParams {
 public:
  explicit McpParams(const nlohmann::json& arguments) : arguments_(arguments) {}

  /** 参数的原始值；没有给出或为 null 时返回空指针。 */
  [[nodiscard]] const nlohmann::json* find(const char* name) const;

  /** 必填的非空字符串。 */
  [[nodiscard]] std::string requireString(const char* name) const;

  /** 可选字符串（可以是空字符串）。 */
  [[nodiscard]] std::optional<std::string> optionalString(const char* name) const;

  /** 可选整数，范围是闭区间。 */
  [[nodiscard]] std::optional<std::int64_t> optionalInteger(const char* name, std::int64_t min = 0, std::int64_t max = MCP_MAX_SAFE_INTEGER) const;

  /** 可选布尔值。 */
  [[nodiscard]] bool optionalBoolean(const char* name, bool fallback) const;

  /** 可选的枚举值；给了别的值时抛出错误。 */
  [[nodiscard]] std::optional<std::string> optionalEnum(const char* name, std::initializer_list<std::string_view> allowed) const;

  /** 枚举值，没有给出时用 fallback。 */
  [[nodiscard]] std::string enumOr(const char* name, std::initializer_list<std::string_view> allowed, std::string_view fallback) const;

  /** 可选地址。 */
  [[nodiscard]] std::optional<std::uint32_t> optionalAddress(const char* name, std::uint32_t maxValue = 0xFFFF) const;

  /** 可选数组；没有给出时返回空指针。 */
  [[nodiscard]] const nlohmann::json* optionalArray(const char* name) const;

 private:
  const nlohmann::json& arguments_;
};

}  // namespace ember::infra::debug
