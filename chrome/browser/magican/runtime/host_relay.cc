// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/host_relay.h"

#include <optional>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "net/http/http_response_headers.h"
#include "net/http/http_util.h"

namespace magican::runtime {
namespace {

// container_host_relay.py (magician desktop/src-tauri/src), passed to
// `python3 -c`. The literal starts with a newline that is not part of it.
constexpr char kWorker[] = R"py(
"""Linux half of the desktop-owned stdio relay (Python standard library only).

The desktop supplies this program through container exec, never a network
listener on the Mac. Closing that private stdin revokes access immediately.
HTTP is deliberately sequential, bounded, loopback-only and connection-close.
"""
import base64
import http.server
import json
import os
import queue
import sys
import threading

MAX_BODY = 1024 * 1024
MAX_FRAME = 48 * 1024 * 1024


def serve(port=3017):
    replies = queue.Queue(maxsize=1)

    def receive():
        while True:
            line = sys.stdin.buffer.readline(MAX_FRAME + 1)
            if not line or len(line) > MAX_FRAME or not line.endswith(b"\n"):
                # Also kills an in-flight HTTP request; never leave an orphan
                # gateway behind after the desktop/exec connection goes away.
                os._exit(0)
            try:
                replies.put(json.loads(line), timeout=1)
            except Exception:
                os._exit(1)

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"

        def setup(self):
            super().setup()
            self.connection.settimeout(15)

        def log_message(self, *args):
            # No request contents, scripts, pixels or message text in logs.
            pass

        def forward(self):
            self.close_connection = True
            lengths = self.headers.get_all("Content-Length", [])
            if (len(lengths) > 1 or self.headers.get("Transfer-Encoding")
                    or self.headers.get("Origin") or self.headers.get("Upgrade")
                    or self.headers.get("Expect")):
                self.send_error(400)
                return
            length = lengths[0] if lengths else "0"
            if (not length.isascii() or not length.isdigit()
                    or int(length) > MAX_BODY):
                self.send_error(413)
                return
            body = self.rfile.read(int(length))
            if len(body) != int(length):
                self.send_error(400)
                return
            request = {"method": self.command, "path": self.path,
                       "body": base64.b64encode(body).decode("ascii")}
            sys.stdout.write(json.dumps(request, separators=(",", ":")) + "\n")
            sys.stdout.flush()
            try:
                response = replies.get(timeout=145)
                data = base64.b64decode(response["body"], validate=True)
                status = response["status"]
                if not isinstance(status, int) or not 200 <= status <= 599:
                    raise ValueError("invalid status")
            except Exception:
                # A late response must never be consumed by the next request.
                os._exit(1)
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(data)

        do_GET = forward
        do_POST = forward

    class Server(http.server.HTTPServer):
        allow_reuse_address = True
        request_queue_size = 8

        def handle_error(self, request, client_address):
            pass

    # Bind before signalling readiness. An existing listener is an error, never
    # something to kill or silently adopt.
    server = Server(("127.0.0.1", port), Handler)
    threading.Thread(target=receive, daemon=True).start()
    print('{"ready":1}', flush=True)
    server.serve_forever()


if __name__ == "__main__":
    serve()
)py";

constexpr char kForbiddenBody[] =
    R"({"error":"route not available through container relay"})";
constexpr char kIMessagePath[] = "/host/imessage/query";
constexpr char kIMessageStatusPath[] = "/host/imessage/status";
constexpr char kIMessageUnavailable[] =
    "iMessage queries are not available through Magican Browser";
// What the gateway answers for a denied Full Disk Access preflight
// (host_group3.cc MessagesStatusReply on wt/x1-edge-e2e 997ab34c6d).
constexpr char kIMessageNotReadable[] = R"({"readable":false})";
// A guarded route with no owner token to present (X1 r1 I1).
constexpr char kNoHostToken[] = "host gateway token unavailable";

std::string ErrorBody(std::string_view error) {
  return base::WriteJson(base::DictValue().Set("error", error))
      .value_or(R"({"error":"relay error"})");
}

bool IsAxAction(std::string_view action) {
  if (action.empty() || action.size() > 64) {
    return false;
  }
  for (char c : action) {
    if (!base::IsAsciiLower(c) && c != '-' && c != '_') {
      return false;
    }
  }
  return true;
}

}  // namespace

std::string_view HostRelayWorker() {
  return std::string_view(kWorker).substr(1);
}

bool RelayRouteAllowed(std::string_view method, std::string_view path) {
  if (method == "GET") {
    return path == "/health" || path == "/host/runtime/endpoints" ||
           path == "/host/status" || path == "/host/presence/status" ||
           path == "/host/automation/status" ||
           path == "/host/imessage/status" || path == "/host/speech/status";
  }
  if (method == "POST") {
    if (path == "/host/screen/capture" || path == "/host/applescript" ||
        path == kIMessagePath || path == "/host/overlay/draw" ||
        path == "/host/overlay/status" ||
        path == "/host/contextual-assist/open" || path == "/host/app/open" ||
        path == "/host/reminders/create" || path == "/host/speech/transcribe" ||
        path == "/host/speech/synthesize") {
      return true;
    }
    constexpr std::string_view kAxPrefix = "/host/ax/";
    return path.starts_with(kAxPrefix) &&
           IsAxAction(path.substr(kAxPrefix.size()));
  }
  return false;
}

bool IsRelayReadyFrame(std::string_view line) {
  const std::optional<base::Value> json =
      base::JSONReader::Read(line, base::JSON_PARSE_RFC);
  if (!json || !json->is_dict() || json->GetDict().size() != 1) {
    return false;
  }
  const base::Value* ready = json->GetDict().Find("ready");
  return ready && ready->is_int() && ready->GetInt() == 1;
}

std::optional<RelayRequest> ParseRelayRequest(std::string_view line) {
  const std::optional<base::Value> json =
      base::JSONReader::Read(line, base::JSON_PARSE_RFC);
  if (!json || !json->is_dict() || json->GetDict().size() != 3) {
    return std::nullopt;
  }
  const base::DictValue& dict = json->GetDict();
  const std::string* method = dict.FindString("method");
  const std::string* path = dict.FindString("path");
  const std::string* body = dict.FindString("body");
  if (!method || !path || !body) {
    return std::nullopt;
  }
  return RelayRequest{*method, *path, *body};
}

bool RelayRouteExempt(std::string_view method, std::string_view path) {
  return (method == "GET" &&
          (path == "/health" || path == "/host/runtime/endpoints")) ||
         (method == "POST" && path == "/host/contextual-assist/open");
}

std::pair<int, std::string> ForwardRelayRequest(const RelayRequest& request,
                                                HostTokenSource host_token,
                                                GatewayCall gateway) {
  if (!RelayRouteAllowed(request.method, request.path)) {
    return {403, kForbiddenBody};
  }
  std::string body;
  if (!base::Base64Decode(request.body, &body)) {
    return {502, ErrorBody("invalid relay body")};
  }
  if (body.size() > kRelayRequestLimit) {
    return {502, ErrorBody("relay body too large")};
  }
  if (request.path == kIMessagePath) {
    return {501, ErrorBody(kIMessageUnavailable)};
  }
  // X1 r1 I2: a positive status means the process that answers it can serve
  // the query (P2-seam3-table.md:477). This relay cannot, so it never asks
  // the gateway, whose quiet FDA preflight may say readable:true.
  if (request.path == kIMessageStatusPath) {
    return {200, kIMessageNotReadable};
  }
  // X1 r1 I1: the owner's token, on the Mac only. No token fails closed.
  std::optional<std::string> token;
  if (!RelayRouteExempt(request.method, request.path)) {
    token = host_token();
    if (!token || !IsHostGatewayToken(*token)) {
      return {503, ErrorBody(kNoHostToken)};
    }
  }
  GatewayResponse response =
      gateway(request.method, request.path, body, token.value_or(""));
  if (!response.has_value()) {
    return {502, ErrorBody(response.error())};
  }
  return std::move(response.value());
}

std::string RelayResponseFrame(int status, std::string_view body) {
  // Base64 needs no JSON escaping.
  return base::StrCat({R"({"status":)", base::NumberToString(status),
                       R"(,"body":")", base::Base64Encode(body), "\"}\n"});
}

std::string BuildGatewayRequest(std::string_view method,
                                std::string_view path,
                                std::string_view body,
                                std::string_view host_token) {
  // Never a caller-provided origin, header or redirect (:86-91). The token
  // is the only header the relay adds (:114-128).
  std::string token_header;
  if (!host_token.empty()) {
    token_header = base::StrCat({"\r\n", kHostTokenHeader, ": ", host_token});
  }
  return base::StrCat({method, " ", path,
                       " HTTP/1.1\r\nHost: ", kRelayGatewayHost, ":",
                       base::NumberToString(kRelayGatewayPort),
                       "\r\nContent-Type: application/json\r\nContent-Length: ",
                       base::NumberToString(body.size()), token_header,
                       "\r\nConnection: close\r\n\r\n", body});
}

GatewayResponse ParseGatewayResponse(std::string_view raw) {
  const size_t end = net::HttpUtil::LocateEndOfHeaders(base::as_byte_span(raw));
  if (end == std::string::npos || end > kMaxGatewayHeaderBytes) {
    return base::unexpected(std::string("desktop gateway unavailable"));
  }
  const scoped_refptr<net::HttpResponseHeaders> headers =
      net::HttpResponseHeaders::TryToCreate(raw.substr(0, end));
  if (!headers) {
    return base::unexpected(std::string("desktop gateway unavailable"));
  }
  std::string_view body = raw.substr(end);
  // The gateway answers with a length and closes (host_gateway.rs:4151).
  if (headers->IsChunkEncoded()) {
    return base::unexpected(std::string("gateway response failed"));
  }
  if (const std::optional<std::string> length =
          headers->GetNormalizedHeader("Content-Length")) {
    size_t expected = 0;
    if (!base::StringToSizeT(*length, &expected)) {
      return base::unexpected(std::string("gateway response failed"));
    }
    if (expected > kRelayResponseLimit) {
      return base::unexpected(std::string("gateway response too large"));
    }
    if (body.size() < expected) {
      return base::unexpected(std::string("gateway response failed"));
    }
    body = body.substr(0, expected);
  }
  if (body.size() > kRelayResponseLimit) {
    return base::unexpected(std::string("gateway response too large"));
  }
  return std::pair<int, std::string>(headers->response_code(),
                                     std::string(body));
}

}  // namespace magican::runtime
