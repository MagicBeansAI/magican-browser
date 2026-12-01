// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_H_

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/functional/function_ref.h"
#include "base/types/expected.h"

// The pure half of Tauri's container host relay (container_host_relay.rs):
// the worker program, the route allowlist, the frames and the gateway call.
// Request and response bodies are never logged.
namespace magican::runtime {

// REQUEST_LIMIT and RESPONSE_LIMIT (container_host_relay.rs:12-13).
inline constexpr size_t kRelayRequestLimit = 1024 * 1024;
inline constexpr size_t kRelayResponseLimit = 32 * 1024 * 1024;
// A frame from the container, newline included: the request limit with
// base64 and JSON overhead (:130-136).
inline constexpr size_t kRelayMaxFrame = 2 * kRelayRequestLimit;

// Headers the gateway may send before the body.
inline constexpr size_t kMaxGatewayHeaderBytes = 64 * 1024;

// The only gateway the relay talks to (:88).
inline constexpr char kRelayGatewayHost[] = "127.0.0.1";
inline constexpr int kRelayGatewayPort = 3017;

// container_host_relay.py, which runs in the container under
// `python3 -u -c`. Tauri's text, with two lines reflowed to fit 80 columns.
std::string_view HostRelayWorker();

// allowed() (:23-58): the methods and paths the container may reach.
bool RelayRouteAllowed(std::string_view method, std::string_view path);

// The worker's first line must be exactly {"ready": 1} (:143-151).
bool IsRelayReadyFrame(std::string_view line);

// A request frame: exactly the string fields method, path and body (base64),
// as serde's deny_unknown_fields Request (:15-21).
struct RelayRequest {
  std::string method;
  std::string path;
  std::string body;
};
std::optional<RelayRequest> ParseRelayRequest(std::string_view line);

// What the gateway answered: the HTTP status and the body, or an error
// string for the worker.
using GatewayResponse =
    base::expected<std::pair<int, std::string>, std::string>;

// One HTTP call to 127.0.0.1:3017 with a decoded body. Blocking.
using GatewayCall = base::FunctionRef<GatewayResponse(std::string_view method,
                                                      std::string_view path,
                                                      std::string_view body)>;

// forward() (:60-107): 403 for a route off the allowlist, 502 with
// {"error": ...} for a bad body or a failed call, else the gateway's answer.
// The iMessage query, which Tauri answers itself from host_imessage.rs, is
// 501 here: the browser has no port of it. So the Messages status is
// {"readable":false} from the relay itself, never the gateway's, which
// could say readable:true for a query the relay cannot serve (X1 r1 I2).
std::pair<int, std::string> ForwardRelayRequest(const RelayRequest& request,
                                                GatewayCall gateway);

// {"status": <status>, "body": <base64>} and a newline (:159-162).
std::string RelayResponseFrame(int status, std::string_view body);

// The HTTP/1.1 request the relay sends, with Connection: close.
std::string BuildGatewayRequest(std::string_view method,
                                std::string_view path,
                                std::string_view body);

// A whole gateway response, read until the server closed. Missing headers
// are "desktop gateway unavailable", as reqwest's send() fails; a short,
// chunked or malformed body is "gateway response failed"; one over the
// limit is "gateway response too large".
GatewayResponse ParseGatewayResponse(std::string_view raw);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_HOST_RELAY_H_
