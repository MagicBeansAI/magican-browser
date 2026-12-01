// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/host_relay.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

constexpr char kForbidden[] =
    R"({"error":"route not available through container relay"})";

TEST(MagicanHostRelay, AllowlistIsTauris) {
  // container_routing_relay_excludes_typed_authority_and_noncanonical_paths.
  for (const char* path : {
           "/host/apps/macos/pairing/start",
           "/host/apps/android/owner/status",
           "/host/ax/../apps/macos/action",
           "/host/ax/%2e%2e",
           "/host/applescript?x=1",
           "http://example.test/host/applescript",
           "//example.test",
           "/host/ax/click\r\nX: y",
           "/host/ax/",
           "/host/ax/Click",
           "/host/ax/"
           "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
       }) {
    EXPECT_FALSE(RelayRouteAllowed("POST", path)) << path;
  }
  EXPECT_FALSE(RelayRouteAllowed("GET", "/host/applescript"));
  EXPECT_FALSE(RelayRouteAllowed("PUT", "/health"));
  EXPECT_FALSE(RelayRouteAllowed("get", "/health"));
  EXPECT_TRUE(RelayRouteAllowed("POST", "/host/ax/snapshot"));
  EXPECT_TRUE(RelayRouteAllowed("POST", "/host/ax/press_key-now"));
  EXPECT_TRUE(RelayRouteAllowed("POST", "/host/applescript"));
  EXPECT_TRUE(RelayRouteAllowed("POST", "/host/imessage/query"));
  EXPECT_TRUE(RelayRouteAllowed("GET", "/host/automation/status"));
  EXPECT_TRUE(RelayRouteAllowed("GET", "/health"));
}

TEST(MagicanHostRelay, ReadyFrameIsExact) {
  EXPECT_TRUE(IsRelayReadyFrame("{\"ready\":1}\n"));
  EXPECT_TRUE(IsRelayReadyFrame("{\"ready\": 1}"));
  EXPECT_FALSE(IsRelayReadyFrame("{\"ready\":1.5}\n"));
  EXPECT_FALSE(IsRelayReadyFrame("{\"ready\":\"1\"}\n"));
  EXPECT_FALSE(IsRelayReadyFrame("{\"ready\":1,\"x\":2}\n"));
  EXPECT_FALSE(IsRelayReadyFrame("ready\n"));
}

TEST(MagicanHostRelay, RequestFramesDenyUnknownFields) {
  const std::optional<RelayRequest> request = ParseRelayRequest(
      R"({"method":"POST","path":"/host/applescript","body":"e30="})"
      "\n");
  ASSERT_TRUE(request.has_value());
  EXPECT_EQ(request->method, "POST");
  EXPECT_EQ(request->path, "/host/applescript");
  EXPECT_EQ(request->body, "e30=");
  for (const char* line : {
           R"({"method":"GET","path":"/health"})",
           R"({"method":"GET","path":"/health","body":"","x":1})",
           R"({"method":"GET","path":"/health","body":1})",
           R"(["GET","/health",""])",
           "not json",
       }) {
    EXPECT_FALSE(ParseRelayRequest(line).has_value()) << line;
  }
}

// A host token as both gateway owners write it: 64 hex digits.
constexpr char kToken[] =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

std::optional<std::string> OwnerToken() {
  return std::string(kToken);
}

std::optional<std::string> NoToken() {
  return std::nullopt;
}

TEST(MagicanHostRelay, ForwardRefusesWithoutCallingTheGateway) {
  int calls = 0;
  const auto gateway = [&calls](std::string_view, std::string_view,
                                std::string_view,
                                std::string_view) -> GatewayResponse {
    ++calls;
    return std::pair<int, std::string>(200, "{}");
  };
  EXPECT_EQ(
      ForwardRelayRequest({"POST", "/host/apps/x", ""}, &OwnerToken, gateway),
      std::make_pair(403, std::string(kForbidden)));
  EXPECT_EQ(
      ForwardRelayRequest({"POST", "/host/applescript", "!!"}, &OwnerToken,
                          gateway),
      std::make_pair(502, std::string(R"({"error":"invalid relay body"})")));
  const std::string too_big =
      base::Base64Encode(std::string(kRelayRequestLimit + 1, 'a'));
  EXPECT_EQ(
      ForwardRelayRequest({"POST", "/host/applescript", too_big}, &OwnerToken,
                          gateway),
      std::make_pair(502, std::string(R"({"error":"relay body too large"})")));
  const std::pair<int, std::string> imessage = ForwardRelayRequest(
      {"POST", "/host/imessage/query", ""}, &OwnerToken, gateway);
  EXPECT_EQ(imessage.first, 501);
  EXPECT_EQ(calls, 0);
}

// X1 r1 I2: the query is 501, so the status never says readable:true, even
// when the gateway's own Full Disk Access preflight would.
TEST(MagicanHostRelay, MessagesStatusIsNeverReadable) {
  int calls = 0;
  const auto granted = [&calls](std::string_view, std::string_view,
                                std::string_view,
                                std::string_view) -> GatewayResponse {
    ++calls;
    return std::pair<int, std::string>(200, R"({"readable":true})");
  };
  EXPECT_EQ(ForwardRelayRequest({"GET", "/host/imessage/status", ""},
                                &OwnerToken, granted),
            std::make_pair(200, std::string(R"({"readable":false})")));
  EXPECT_EQ(calls, 0);
  // Only GET reaches it, as before.
  EXPECT_EQ(ForwardRelayRequest({"POST", "/host/imessage/status", ""},
                                &OwnerToken, granted),
            std::make_pair(403, std::string(kForbidden)));
  EXPECT_EQ(calls, 0);
}

TEST(MagicanHostRelay, ForwardPassesTheDecodedBodyAndTheAnswer) {
  std::string seen;
  const auto gateway = [&seen](std::string_view method, std::string_view path,
                               std::string_view body,
                               std::string_view) -> GatewayResponse {
    seen =
        std::string(method) + " " + std::string(path) + " " + std::string(body);
    return std::pair<int, std::string>(207, "answer");
  };
  EXPECT_EQ(ForwardRelayRequest(
                {"POST", "/host/applescript", base::Base64Encode("{\"a\":1}")},
                &OwnerToken, gateway),
            std::make_pair(207, std::string("answer")));
  EXPECT_EQ(seen, "POST /host/applescript {\"a\":1}");

  const auto down = [](std::string_view, std::string_view, std::string_view,
                       std::string_view) -> GatewayResponse {
    return base::unexpected(std::string("desktop gateway unavailable"));
  };
  EXPECT_EQ(
      ForwardRelayRequest({"GET", "/health", ""}, &OwnerToken, down),
      std::make_pair(
          502, std::string(R"({"error":"desktop gateway unavailable"})")));
}

// X1 r1 I1: the gateway's exempt list, as far as the relay allows it.
TEST(MagicanHostRelay, ExemptRoutesAreTheGatewaysOwn) {
  EXPECT_TRUE(RelayRouteExempt("GET", "/health"));
  EXPECT_TRUE(RelayRouteExempt("GET", "/host/runtime/endpoints"));
  EXPECT_TRUE(RelayRouteExempt("POST", "/host/contextual-assist/open"));
  EXPECT_FALSE(RelayRouteExempt("POST", "/health"));
  EXPECT_FALSE(RelayRouteExempt("GET", "/host/status"));
  EXPECT_FALSE(RelayRouteExempt("GET", "/host/speech/status"));
  EXPECT_FALSE(RelayRouteExempt("POST", "/host/screen/capture"));
  EXPECT_FALSE(RelayRouteExempt("POST", "/host/applescript"));
  EXPECT_FALSE(RelayRouteExempt("POST", "/host/ax/snapshot"));
  EXPECT_FALSE(RelayRouteExempt("GET", "/health/"));
}

// X1 r1 I1: a guarded route carries the owner's token; an exempt one goes
// without it and never reads it.
TEST(MagicanHostRelay, GuardedRoutesCarryTheOwnersToken) {
  int reads = 0;
  const auto token = [&reads]() -> std::optional<std::string> {
    ++reads;
    return std::string(kToken);
  };
  std::vector<std::string> presented;
  const auto gateway = [&presented](
                           std::string_view, std::string_view, std::string_view,
                           std::string_view host_token) -> GatewayResponse {
    presented.emplace_back(host_token);
    return std::pair<int, std::string>(200, "{}");
  };
  for (const RelayRequest& request : std::vector<RelayRequest>{
           {"POST", "/host/screen/capture", ""},
           {"POST", "/host/ax/snapshot", ""},
           {"POST", "/host/speech/transcribe", ""},
           {"GET", "/host/status", ""},
       }) {
    EXPECT_EQ(ForwardRelayRequest(request, token, gateway).first, 200)
        << request.path;
  }
  EXPECT_EQ(reads, 4);
  EXPECT_EQ(presented, std::vector<std::string>(4, kToken));

  presented.clear();
  for (const RelayRequest& request : std::vector<RelayRequest>{
           {"GET", "/health", ""},
           {"GET", "/host/runtime/endpoints", ""},
           {"POST", "/host/contextual-assist/open", ""},
       }) {
    EXPECT_EQ(ForwardRelayRequest(request, token, gateway).first, 200)
        << request.path;
  }
  EXPECT_EQ(reads, 4);
  EXPECT_EQ(presented, std::vector<std::string>(3, ""));
}

// X1 r1 I1: no owner token, or a malformed one, fails closed for a guarded
// route without reaching the gateway. Health still works.
TEST(MagicanHostRelay, GuardedRoutesFailClosedWithoutAToken) {
  int calls = 0;
  const auto gateway = [&calls](std::string_view, std::string_view,
                                std::string_view,
                                std::string_view) -> GatewayResponse {
    ++calls;
    return std::pair<int, std::string>(200, "{}");
  };
  const std::pair<int, std::string> unavailable(
      503, R"({"error":"host gateway token unavailable"})");
  EXPECT_EQ(ForwardRelayRequest({"POST", "/host/screen/capture", ""}, &NoToken,
                                gateway),
            unavailable);
  const auto bad = []() -> std::optional<std::string> {
    return std::string(kToken) + "\r\nX-Other: 1";
  };
  EXPECT_EQ(ForwardRelayRequest({"GET", "/host/status", ""}, bad, gateway),
            unavailable);
  EXPECT_EQ(calls, 0);
  EXPECT_EQ(ForwardRelayRequest({"GET", "/health", ""}, &NoToken, gateway),
            std::make_pair(200, std::string("{}")));
  EXPECT_EQ(calls, 1);
}

TEST(MagicanHostRelay, ResponseFrame) {
  EXPECT_EQ(RelayResponseFrame(200, "{}"),
            "{\"status\":200,\"body\":\"e30=\"}\n");
  EXPECT_EQ(RelayResponseFrame(502, ""), "{\"status\":502,\"body\":\"\"}\n");
}

TEST(MagicanHostRelay, GatewayRequestIsFixed) {
  EXPECT_EQ(BuildGatewayRequest("POST", "/host/ax/snapshot", "{}", ""),
            "POST /host/ax/snapshot HTTP/1.1\r\nHost: 127.0.0.1:3017\r\n"
            "Content-Type: application/json\r\nContent-Length: 2\r\n"
            "Connection: close\r\n\r\n{}");
}

// X1 r1 I1: the token is the one header added, on the Mac side only.
TEST(MagicanHostRelay, GatewayRequestCarriesTheHostToken) {
  EXPECT_EQ(BuildGatewayRequest("GET", "/host/status", "", kToken),
            std::string("GET /host/status HTTP/1.1\r\nHost: 127.0.0.1:3017\r\n"
                        "Content-Type: application/json\r\nContent-Length: 0"
                        "\r\nx-magician-host-token: ") +
                kToken + "\r\nConnection: close\r\n\r\n");
  // The relay's answer to the container never carries it.
  EXPECT_EQ(RelayResponseFrame(200, "{}").find(kToken), std::string::npos);
}

TEST(MagicanHostRelay, GatewayResponses) {
  EXPECT_EQ(ParseGatewayResponse("HTTP/1.1 200 OK\r\nContent-Type: "
                                 "application/json\r\nContent-Length: 2\r\n"
                                 "Connection: close\r\n\r\n{}trailing"),
            std::make_pair(200, std::string("{}")));
  EXPECT_EQ(ParseGatewayResponse("HTTP/1.1 404 Not Found\r\n\r\nno length"),
            std::make_pair(404, std::string("no length")));
  EXPECT_EQ(
      ParseGatewayResponse("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n{}"),
      base::unexpected(std::string("gateway response failed")));
  EXPECT_EQ(ParseGatewayResponse("HTTP/1.1 200 OK\r\nTransfer-Encoding: "
                                 "chunked\r\n\r\n2\r\n{}\r\n0\r\n\r\n"),
            base::unexpected(std::string("gateway response failed")));
  EXPECT_EQ(ParseGatewayResponse(
                "HTTP/1.1 200 OK\r\nContent-Length: 99999999999\r\n\r\n"),
            base::unexpected(std::string("gateway response too large")));
  EXPECT_EQ(ParseGatewayResponse(""),
            base::unexpected(std::string("desktop gateway unavailable")));
  EXPECT_EQ(ParseGatewayResponse("HTTP/1.1 200 OK\r\nContent-Le"),
            base::unexpected(std::string("desktop gateway unavailable")));
}

TEST(MagicanHostRelay, WorkerIsTheTauriProgram) {
  const std::string_view worker = HostRelayWorker();
  EXPECT_TRUE(worker.starts_with("\"\"\"Linux half of the desktop-owned"));
  EXPECT_NE(worker.find("def serve(port=3017):"), std::string_view::npos);
  EXPECT_NE(worker.find("print('{\"ready\":1}', flush=True)"),
            std::string_view::npos);
  EXPECT_TRUE(worker.ends_with("    serve()\n"));
}

}  // namespace
}  // namespace magican::runtime
