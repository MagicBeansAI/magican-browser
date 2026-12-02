// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_EDGE_EDGE_PROTOCOL_H_
#define CHROME_BROWSER_MAGICAN_EDGE_EDGE_PROTOCOL_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "base/values.h"

namespace magican::edge {

inline constexpr std::string_view kDeadlineExceeded = "deadline_exceeded";

inline constexpr size_t kMaxServerMessageBytes = 1024 * 1024;
// Gap 5: native remote browser control. A distinct name, so a server still
// holding Desktop's legacy "browser.cdp" manifest gets the unavailable
// answer, never a fallback (EdgeService only admits advertised names).
inline constexpr std::string_view kBrowserControl = "browser.control";
inline constexpr std::string_view kCua = "host.cua";
inline constexpr std::string_view kMessages = "host.imessage";

struct Capability {
  std::string name;
  uint64_t generation;
  std::vector<std::string> operations;
  size_t max_request_bytes;
  size_t max_response_bytes;
  int max_in_flight;
};

struct Session {
  std::string id;
  uint64_t generation;
  int heartbeat_ms;
  int lease_ms;
  int max_in_flight;
  // The server's clock at admission (Unix ms): Gap 5 converts the server's
  // grant times to the browser's clock with it (X3 r3 I3).
  int64_t server_time_ms = 0;
};

struct Invocation {
  std::string session_id;
  uint64_t session_generation;
  std::string request_id;
  std::string idempotency_key;
  std::string capability;
  std::string operation;
  std::string workspace_id;
  std::string device_id;
  uint64_t capability_generation;
  std::string execution_id;
  uint64_t execution_epoch;
  int64_t deadline_ms;
  int64_t grant_expires_at_ms;
  size_t max_request_bytes;
  size_t max_response_bytes;
  base::Value payload;
};

struct Cancellation {
  std::string session_id;
  uint64_t session_generation;
  std::string request_id;
};

// Gap 5 (C1, X3 r1 I6): the server cancelled an execution. The browser ends
// that execution's browser.control lanes up to `execution_epoch` and refuses
// those epochs afterwards. Per-call `cancel` stays as it is.
struct ExecutionCancellation {
  std::string session_id;
  uint64_t session_generation;
  std::string workspace_id;
  std::string device_id;
  std::string execution_id;
  uint64_t execution_epoch;
};

using ServerMessage =
    std::variant<Session, Invocation, Cancellation, ExecutionCancellation>;

// Mirrors runtime-core/src/edge.rs. Credentials and raw frames stay with the
// transport. The caller logs fixed codes for rejected messages.
std::optional<ServerMessage> DecodeServerMessage(std::string_view json,
                                                 int64_t now_ms);
bool IsOperationToken(std::string_view token);
bool CanDispatch(const Invocation& invocation,
                 const Session& session,
                 std::string_view device_id,
                 std::string_view workspace_id,
                 const Capability& capability);
// Identifies a repeat of an admitted operation while the original is active.
// Request IDs are transport correlation IDs and can differ on a retry.
bool IsSameInFlightOperation(const Invocation& left, const Invocation& right);
std::string EncodeHello(std::string_view device_id,
                        std::string_view workspace_id,
                        std::string_view client_version,
                        std::string_view instance_id,
                        const std::vector<Capability>& capabilities);
std::string EncodeHeartbeat(const Session& session, int64_t now_ms);
std::string EncodeCapabilityUpdate(const Session& session,
                                   const std::vector<Capability>& capabilities);
std::string EncodeResult(const Invocation& invocation,
                         std::optional<base::Value> payload,
                         std::string_view error_code);

}  // namespace magican::edge

#endif  // CHROME_BROWSER_MAGICAN_EDGE_EDGE_PROTOCOL_H_
