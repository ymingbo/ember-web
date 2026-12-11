/*
 * ------------------------------------------------------------------------
 * 名称：mcp-endpoint.cpp
 * 说明：调试服务上 MCP 端点的实现，见 mcp-endpoint.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "infra/debug/mcp/mcp-endpoint.hpp"

#include <algorithm>
#include <array>
#include <exception>

#include "infra/debug/debug-session.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 支持的协议版本，最后一个是最新的。 */
constexpr std::array<std::string_view, 3> SUPPORTED_VERSIONS{"2025-03-26", "2025-06-18", "2025-11-25"};

bool versionSupported(std::string_view version) { return std::ranges::find(SUPPORTED_VERSIONS, version) != SUPPORTED_VERSIONS.end(); }

/** 处理方法时抛出，转成 JSON-RPC 的错误响应。 */
struct RpcError {
  int code;
  std::string message;
};

std::string dumpJson(const json& message) { return message.dump(-1, ' ', false, json::error_handler_t::replace); }

McpHttpResponse jsonResponse(int status, const json& message) {
  McpHttpResponse response;
  response.status = status;
  response.contentType = "application/json";
  response.body = dumpJson(message);
  return response;
}

json errorMessage(const json& id, int code, std::string text) {
  json error = json::object();
  error["code"] = code;
  error["message"] = std::move(text);
  json message = json::object();
  message["jsonrpc"] = "2.0";
  message["id"] = id;
  message["error"] = std::move(error);
  return message;
}

McpHttpResponse textError(int status, std::string text) {
  McpHttpResponse response;
  response.status = status;
  response.contentType = "text/plain; charset=utf-8";
  response.body = std::move(text);
  return response;
}

/** 通知与响应被接受：202，没有内容。 */
McpHttpResponse accepted() {
  McpHttpResponse response;
  response.status = 202;
  return response;
}

}  // namespace

McpEndpoint::McpEndpoint(McpOptions options, std::vector<McpTool> tools) : options_(std::move(options)), tools_(std::move(tools)) {}

McpHttpResponse McpEndpoint::handle(const platform::websocket::HttpRequest& request, std::string_view body, const platform::CancellationToken& cancel) const {
  if (request.method != "POST") {
    auto response = textError(405, "MCP 端点只接受 POST");
    response.headers.emplace_back("Allow", "POST");
    return response;
  }
  if (const auto version = request.headers.find("mcp-protocol-version"); version != request.headers.end() && !versionSupported(version->second)) {
    return textError(400, "不支持的 MCP-Protocol-Version：" + version->second);
  }

  const auto message = json::parse(body, nullptr, false);
  if (message.is_discarded()) return jsonResponse(400, errorMessage(nullptr, RPC_PARSE_ERROR, "报文不是合法的 JSON"));
  if (!message.is_object()) return jsonResponse(400, errorMessage(nullptr, RPC_INVALID_REQUEST, "报文必须是单个 JSON-RPC 对象，不支持批量"));

  const auto method = message.find("method");
  if (method == message.end()) {
    // 客户端对服务端请求的响应：本服务不向客户端发请求，收下即可。
    if (message.contains("result") || message.contains("error")) return accepted();
    return jsonResponse(400, errorMessage(nullptr, RPC_INVALID_REQUEST, "不是合法的 JSON-RPC 报文"));
  }
  const auto id = message.find("id");
  const auto version = message.find("jsonrpc");
  const bool idValid = id == message.end() || id->is_string() || id->is_number_integer();
  if (!method->is_string() || version == message.end() || *version != "2.0" || !idValid) {
    return jsonResponse(400, errorMessage(nullptr, RPC_INVALID_REQUEST, "不是合法的 JSON-RPC 2.0 请求"));
  }
  // 没有 id 的是通知：照常接受，不回响应内容。
  if (id == message.end()) return accepted();

  json params = json::object();
  if (const auto it = message.find("params"); it != message.end()) {
    if (!it->is_object()) return jsonResponse(200, errorMessage(*id, RPC_INVALID_PARAMS, "params 必须是对象"));
    params = *it;
  }
  try {
    json response = json::object();
    response["jsonrpc"] = "2.0";
    response["id"] = *id;
    response["result"] = dispatch(method->get<std::string>(), params, cancel);
    return jsonResponse(200, response);
  } catch (const RpcError& error) {
    return jsonResponse(200, errorMessage(*id, error.code, error.message));
  }
}

json McpEndpoint::dispatch(const std::string& method, const json& params, const platform::CancellationToken& cancel) const {
  if (method == "initialize") return initialize(params);
  if (method == "ping") return json::object();
  if (method == "tools/list") return listTools();
  if (method == "tools/call") return callTool(params, cancel);
  throw RpcError{RPC_METHOD_NOT_FOUND, "没有这个方法：" + method};
}

json McpEndpoint::initialize(const json& params) const {
  const auto requested = params.find("protocolVersion");
  if (requested == params.end() || !requested->is_string()) throw RpcError{RPC_INVALID_PARAMS, "initialize 缺少 protocolVersion"};
  // 支持客户端要的版本就用它，否则回我们支持的最新版本，由客户端决定是否继续。
  const auto& text = requested->get_ref<const std::string&>();
  const auto negotiated = versionSupported(text) ? std::string_view(text) : SUPPORTED_VERSIONS.back();

  json info = json::object();
  info["name"] = options_.serverName;
  if (!options_.serverTitle.empty()) info["title"] = options_.serverTitle;
  info["version"] = options_.serverVersion;
  json tools = json::object();
  tools["listChanged"] = false;
  json capabilities = json::object();
  capabilities["tools"] = std::move(tools);

  json result = json::object();
  result["protocolVersion"] = std::string(negotiated);
  result["capabilities"] = std::move(capabilities);
  result["serverInfo"] = std::move(info);
  if (!options_.instructions.empty()) result["instructions"] = options_.instructions;
  return result;
}

json McpEndpoint::listTools() const {
  json tools = json::array();
  for (const auto& tool : tools_) {
    json item = json::object();
    item["name"] = tool.name;
    item["description"] = tool.description;
    item["inputSchema"] = tool.inputSchema;
    tools.push_back(std::move(item));
  }
  json result = json::object();
  result["tools"] = std::move(tools);
  return result;
}

json McpEndpoint::callTool(const json& params, const platform::CancellationToken& cancel) const {
  const auto name = params.find("name");
  if (name == params.end() || !name->is_string()) throw RpcError{RPC_INVALID_PARAMS, "tools/call 缺少 name"};
  const auto toolName = name->get<std::string>();
  json arguments = json::object();
  if (const auto it = params.find("arguments"); it != params.end() && !it->is_null()) {
    if (!it->is_object()) throw RpcError{RPC_INVALID_PARAMS, "arguments 必须是对象"};
    arguments = *it;
  }
  const auto tool = std::ranges::find_if(tools_, [&toolName](const McpTool& candidate) { return candidate.name == toolName; });
  if (tool == tools_.end()) throw RpcError{RPC_INVALID_PARAMS, "没有这个工具：" + toolName};

  McpToolResult result;
  try {
    result = tool->call(arguments, cancel);
  } catch (const shared::CoreError& error) {
    result = mcpFailure(std::string(error.code()) + "：" + error.what());
  } catch (const std::exception& error) {
    if (options_.errors) options_.errors->write({"debug", std::string(shared::ERROR_INTERNAL), error.what(), {{"tool", toolName}}});
    result = mcpFailure("核心内部错误，详情已写入日志");
  }
  json content = json::array();
  for (auto& item : result.content) content.push_back(std::move(item));
  json response = json::object();
  response["content"] = std::move(content);
  response["isError"] = result.isError;
  return response;
}

}  // namespace ember::infra::debug
