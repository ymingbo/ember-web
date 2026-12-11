/*
 * ------------------------------------------------------------------------
 * 名称：mcp-endpoint-test.cpp
 * 说明：MCP 端点逻辑的测试：初始化与版本协商、工具清单、工具调用与错误的两种报告方式、
 *       通知与响应的 202、不合格的报文、只接受 POST、协议版本头、取消标记。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "../support/plugin-test-support.hpp"
#include "infra/debug/mcp/mcp-endpoint.hpp"
#include "shared/errors/core-error.hpp"

namespace {

using ember::infra::debug::McpEndpoint;
using ember::infra::debug::McpHttpResponse;
using ember::infra::debug::McpOptions;
using ember::infra::debug::McpTool;
using ember::infra::debug::McpToolResult;
using ember::platform::CancellationToken;
using ember::platform::websocket::HttpRequest;
using nlohmann::json;
namespace debug = ember::infra::debug;

/** 带三个假工具的端点：echo 原样返回参数，fail 抛核心错误，crash 抛内部异常。 */
struct Rig {
  Rig() : errors(std::make_shared<ember::test::RecordingErrorLog>()) {
    McpOptions options;
    options.serverTitle = "测试模拟器";
    options.serverVersion = "4.5.6";
    options.instructions = "先看说明";
    options.errors = errors;

    std::vector<McpTool> tools;
    McpTool echo;
    echo.name = "echo";
    echo.description = "原样返回参数";
    echo.inputSchema = json{{"type", "object"}};
    echo.call = [](const json& arguments, const CancellationToken& cancel) {
      McpToolResult result;
      result.content.push_back(debug::mcpText(cancel.isCancelled() ? "已取消" : arguments.dump()));
      return result;
    };
    tools.push_back(std::move(echo));

    McpTool fail;
    fail.name = "fail";
    fail.description = "总是失败";
    fail.inputSchema = json{{"type", "object"}};
    fail.call = [](const json&, const CancellationToken&) -> McpToolResult { throw ember::shared::CoreError("test.broken", "坏了"); };
    tools.push_back(std::move(fail));

    McpTool crash;
    crash.name = "crash";
    crash.description = "内部异常";
    crash.inputSchema = json{{"type", "object"}};
    crash.call = [](const json&, const CancellationToken&) -> McpToolResult { throw std::runtime_error("内部细节不能泄露"); };
    tools.push_back(std::move(crash));

    endpoint = std::make_unique<McpEndpoint>(std::move(options), std::move(tools));
  }

  static HttpRequest postRequest() {
    HttpRequest request;
    request.method = "POST";
    request.target = "/mcp";
    return request;
  }

  static json request(const std::string& method, const json& params = json::object(), const json& id = 1) { return json{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}; }

  /** 发一个 POST 请求。 */
  McpHttpResponse post(const std::string& body, const CancellationToken& cancel = CancellationToken()) const { return endpoint->handle(postRequest(), body, cancel); }
  McpHttpResponse post(const json& message, const CancellationToken& cancel = CancellationToken()) const { return post(message.dump(), cancel); }

  /** 发一个请求，返回响应里的 JSON-RPC 报文。 */
  json call(const json& message) const {
    const auto response = post(message);
    EXPECT_EQ(response.status, 200);
    return json::parse(response.body);
  }

  std::shared_ptr<ember::test::RecordingErrorLog> errors;
  std::unique_ptr<McpEndpoint> endpoint;
};

TEST(McpEndpoint, InitializeNegotiatesTheVersionAndDeclaresTools) {
  Rig rig;
  const auto response = rig.post(Rig::request("initialize", {{"protocolVersion", "2025-06-18"}, {"capabilities", json::object()}, {"clientInfo", {{"name", "t"}, {"version", "1"}}}}));
  EXPECT_EQ(response.status, 200);
  EXPECT_EQ(response.contentType, "application/json");
  const auto message = json::parse(response.body);
  EXPECT_EQ(message["jsonrpc"], "2.0");
  EXPECT_EQ(message["id"], 1);
  const auto& result = message["result"];
  EXPECT_EQ(result["protocolVersion"], "2025-06-18");
  EXPECT_EQ(result["capabilities"]["tools"]["listChanged"], false);
  EXPECT_EQ(result["serverInfo"]["name"], "ember");
  EXPECT_EQ(result["serverInfo"]["title"], "测试模拟器");
  EXPECT_EQ(result["serverInfo"]["version"], "4.5.6");
  EXPECT_EQ(result["instructions"], "先看说明");
}

TEST(McpEndpoint, InitializeFallsBackToTheNewestSupportedVersion) {
  Rig rig;
  const auto message = rig.call(Rig::request("initialize", {{"protocolVersion", "1.0.0"}}));
  EXPECT_EQ(message["result"]["protocolVersion"], "2025-11-25");
}

TEST(McpEndpoint, InitializeNeedsAProtocolVersion) {
  Rig rig;
  const auto message = rig.call(Rig::request("initialize"));
  EXPECT_EQ(message["error"]["code"], debug::RPC_INVALID_PARAMS);
}

TEST(McpEndpoint, PingAnswersAnEmptyResult) {
  Rig rig;
  const auto message = rig.call(Rig::request("ping"));
  EXPECT_EQ(message["result"], json::object());
}

TEST(McpEndpoint, ListsToolsWithTheirSchemas) {
  Rig rig;
  const auto message = rig.call(Rig::request("tools/list"));
  const auto& tools = message["result"]["tools"];
  ASSERT_EQ(tools.size(), 3u);
  EXPECT_EQ(tools[0]["name"], "echo");
  EXPECT_EQ(tools[0]["description"], "原样返回参数");
  EXPECT_EQ(tools[0]["inputSchema"]["type"], "object");
  EXPECT_FALSE(tools[0].contains("call"));
}

TEST(McpEndpoint, CallsAToolAndEchoesTheRequestId) {
  Rig rig;
  const auto message = rig.call(Rig::request("tools/call", {{"name", "echo"}, {"arguments", {{"a", 1}}}}, "abc-1"));
  EXPECT_EQ(message["id"], "abc-1");
  EXPECT_EQ(message["result"]["isError"], false);
  ASSERT_EQ(message["result"]["content"].size(), 1u);
  EXPECT_EQ(message["result"]["content"][0]["type"], "text");
  EXPECT_EQ(json::parse(message["result"]["content"][0]["text"].get<std::string>()), (json{{"a", 1}}));

  // 没有 arguments 时按空对象处理。
  const auto bare = rig.call(Rig::request("tools/call", {{"name", "echo"}}));
  EXPECT_EQ(bare["result"]["content"][0]["text"], "{}");
}

TEST(McpEndpoint, ToolFailuresAreResultsNotProtocolErrors) {
  Rig rig;
  const auto failed = rig.call(Rig::request("tools/call", {{"name", "fail"}}));
  EXPECT_FALSE(failed.contains("error"));
  EXPECT_EQ(failed["result"]["isError"], true);
  const auto text = failed["result"]["content"][0]["text"].get<std::string>();
  EXPECT_NE(text.find("test.broken"), std::string::npos);
  EXPECT_NE(text.find("坏了"), std::string::npos);

  // 内部异常的细节只写日志，不返回给客户端。
  const auto crashed = rig.call(Rig::request("tools/call", {{"name", "crash"}}));
  EXPECT_EQ(crashed["result"]["isError"], true);
  EXPECT_EQ(crashed["result"]["content"][0]["text"].get<std::string>().find("内部细节不能泄露"), std::string::npos);
  ASSERT_EQ(rig.errors->entries.size(), 1u);
  EXPECT_EQ(rig.errors->entries[0].code, "core.internal");
  EXPECT_EQ(rig.errors->entries[0].message, "内部细节不能泄露");
  EXPECT_EQ(rig.errors->entries[0].module, "debug");
}

TEST(McpEndpoint, UnknownToolsAndMethodsAreProtocolErrors) {
  Rig rig;
  const auto unknownTool = rig.call(Rig::request("tools/call", {{"name", "nope"}}));
  EXPECT_EQ(unknownTool["error"]["code"], debug::RPC_INVALID_PARAMS);
  EXPECT_NE(unknownTool["error"]["message"].get<std::string>().find("nope"), std::string::npos);
  EXPECT_EQ(rig.call(Rig::request("tools/call"))["error"]["code"], debug::RPC_INVALID_PARAMS);
  EXPECT_EQ(rig.call(Rig::request("tools/call", {{"name", "echo"}, {"arguments", 5}}))["error"]["code"], debug::RPC_INVALID_PARAMS);
  EXPECT_EQ(rig.call(Rig::request("resources/list"))["error"]["code"], debug::RPC_METHOD_NOT_FOUND);
  EXPECT_EQ(rig.call(json{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "ping"}, {"params", json::array()}})["error"]["code"], debug::RPC_INVALID_PARAMS);
}

TEST(McpEndpoint, NotificationsAndResponsesAreAcceptedWithoutABody) {
  Rig rig;
  const auto notification = rig.post(json{{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});
  EXPECT_EQ(notification.status, 202);
  EXPECT_TRUE(notification.body.empty());
  const auto answer = rig.post(json{{"jsonrpc", "2.0"}, {"id", 5}, {"result", json::object()}});
  EXPECT_EQ(answer.status, 202);
  EXPECT_TRUE(answer.body.empty());
}

TEST(McpEndpoint, RejectsMessagesThatAreNotSingleJsonRpcObjects) {
  Rig rig;
  const auto broken = rig.post(std::string("{不是 JSON"));
  EXPECT_EQ(broken.status, 400);
  EXPECT_EQ(json::parse(broken.body)["error"]["code"], debug::RPC_PARSE_ERROR);
  EXPECT_TRUE(json::parse(broken.body)["id"].is_null());

  EXPECT_EQ(rig.post(json::array({Rig::request("ping")})).status, 400);
  EXPECT_EQ(rig.post(json{{"id", 1}, {"method", "ping"}}).status, 400);
  EXPECT_EQ(rig.post(json{{"jsonrpc", "2.0"}, {"id", 1}, {"method", 5}}).status, 400);
  EXPECT_EQ(rig.post(json{{"jsonrpc", "2.0"}, {"id", json::object()}, {"method", "ping"}}).status, 400);
  EXPECT_EQ(rig.post(json{{"jsonrpc", "2.0"}}).status, 400);
}

TEST(McpEndpoint, OnlyPostIsAllowed) {
  Rig rig;
  for (const char* method : {"GET", "DELETE", "PUT"}) {
    HttpRequest request;
    request.method = method;
    request.target = "/mcp";
    const auto response = rig.endpoint->handle(request, "", CancellationToken());
    EXPECT_EQ(response.status, 405) << method;
    ASSERT_EQ(response.headers.size(), 1u) << method;
    EXPECT_EQ(response.headers[0].first, "Allow");
    EXPECT_EQ(response.headers[0].second, "POST");
  }
}

TEST(McpEndpoint, ChecksTheProtocolVersionHeader) {
  Rig rig;
  auto request = Rig::postRequest();
  request.headers["mcp-protocol-version"] = "1999-01-01";
  EXPECT_EQ(rig.endpoint->handle(request, Rig::request("ping").dump(), CancellationToken()).status, 400);
  request.headers["mcp-protocol-version"] = "2025-11-25";
  EXPECT_EQ(rig.endpoint->handle(request, Rig::request("ping").dump(), CancellationToken()).status, 200);
}

TEST(McpEndpoint, PassesTheCancellationTokenToTools) {
  Rig rig;
  CancellationToken cancelled;
  cancelled.cancel();
  const auto response = rig.post(Rig::request("tools/call", {{"name", "echo"}}), cancelled);
  EXPECT_EQ(json::parse(response.body)["result"]["content"][0]["text"], "已取消");
}

}  // namespace
