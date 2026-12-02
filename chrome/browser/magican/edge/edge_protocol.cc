// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/edge_protocol.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"

namespace magican::edge {
namespace {

constexpr double kMaxSafeInteger = 9007199254740991.0;
constexpr int kProtocolVersion = 1;
constexpr int kMaxLeaseMs = 5 * 60 * 1000;
constexpr int kMinLeaseMs = 5000;
constexpr int kMaxInFlight = 64;
constexpr size_t kMaxIdentifierBytes = 160;
constexpr size_t kMaxPayloadBytes = 48 * 1024 * 1024;

const std::string* Identifier(const base::DictValue& fields,
                              std::string_view key) {
  const std::string* value = fields.FindString(key);
  if (!value || value->size() > kMaxIdentifierBytes ||
      base::TrimWhitespaceASCII(*value, base::TRIM_ALL).empty() ||
      std::ranges::any_of(
          *value, [](unsigned char c) { return c < 0x20 || c == 0x7f; })) {
    return nullptr;
  }
  return value;
}

// base::Value stores large JSON integers as doubles. Refuse integers outside
// the exact range before a session generation or deadline can be compared.
std::optional<int64_t> PositiveInteger(const base::DictValue& fields,
                                       std::string_view key) {
  const std::optional<double> value = fields.FindDouble(key);
  if (!value || !std::isfinite(*value) || *value < 1 ||
      *value > kMaxSafeInteger || std::trunc(*value) != *value) {
    return std::nullopt;
  }
  return static_cast<int64_t>(*value);
}

std::optional<Session> DecodeSession(const base::DictValue& body) {
  const std::string* id = Identifier(body, "session_id");
  auto generation = PositiveInteger(body, "session_generation");
  auto version = PositiveInteger(body, "protocol_version");
  auto lease = PositiveInteger(body, "lease_duration_ms");
  auto heartbeat = PositiveInteger(body, "heartbeat_interval_ms");
  auto max_in_flight = PositiveInteger(body, "max_in_flight_calls");
  auto server_time = PositiveInteger(body, "server_time_ms");
  if (body.size() != 7 || !id || !generation || version != kProtocolVersion ||
      !lease || *lease < kMinLeaseMs || *lease > kMaxLeaseMs || !heartbeat ||
      *heartbeat > *lease / 2 || !max_in_flight ||
      *max_in_flight > kMaxInFlight || !server_time) {
    return std::nullopt;
  }
  return Session{*id,
                 static_cast<uint64_t>(*generation),
                 static_cast<int>(*heartbeat),
                 static_cast<int>(*lease),
                 static_cast<int>(*max_in_flight),
                 *server_time};
}

std::optional<Invocation> DecodeInvocation(base::DictValue& body,
                                           int64_t now_ms) {
  const std::string* session = Identifier(body, "session_id");
  auto session_generation = PositiveInteger(body, "session_generation");
  const std::string* request = Identifier(body, "request_id");
  const std::string* idempotency_key = Identifier(body, "idempotency_key");
  const std::string* capability = Identifier(body, "capability");
  const std::string* operation = Identifier(body, "operation");
  auto deadline = PositiveInteger(body, "deadline_at_ms");
  const base::DictValue* grant = body.FindDict("grant");
  const base::Value* payload = body.Find("payload");
  if (body.size() != 9 || !session || !session_generation || !request ||
      !idempotency_key || !capability ||
      !IsOperationToken(*capability) || !operation ||
      !IsOperationToken(*operation) || !deadline || *deadline <= now_ms ||
      !grant || grant->size() != 12 || !payload) {
    return std::nullopt;
  }
  const std::string* workspace = Identifier(*grant, "workspace_id");
  const std::string* device = Identifier(*grant, "device_id");
  const std::string* granted_capability = Identifier(*grant, "capability");
  const std::string* granted_operation = Identifier(*grant, "operation");
  auto generation = PositiveInteger(*grant, "capability_generation");
  const std::string* execution_id = Identifier(*grant, "execution_id");
  auto execution_epoch = PositiveInteger(*grant, "execution_epoch");
  auto issued_at = PositiveInteger(*grant, "issued_at_ms");
  auto expires_at = PositiveInteger(*grant, "expires_at_ms");
  auto request_limit = PositiveInteger(*grant, "max_request_bytes");
  auto response_limit = PositiveInteger(*grant, "max_response_bytes");
  if (!Identifier(*grant, "grant_id") || !execution_id || !execution_epoch ||
      !workspace || !device || !generation || !granted_capability ||
      *capability != *granted_capability || !granted_operation ||
      *operation != *granted_operation || !issued_at || !expires_at ||
      *expires_at <= *issued_at || *deadline > *expires_at || !request_limit ||
      *request_limit > static_cast<int64_t>(kMaxPayloadBytes) ||
      !response_limit ||
      *response_limit > static_cast<int64_t>(kMaxPayloadBytes)) {
    return std::nullopt;
  }
  const auto payload_json = base::WriteJson(*payload);
  if (!payload_json ||
      payload_json->size() > static_cast<size_t>(*request_limit)) {
    return std::nullopt;
  }
  return Invocation{*session,
                    static_cast<uint64_t>(*session_generation),
                    *request,
                    *idempotency_key,
                    *capability,
                    *operation,
                    *workspace,
                    *device,
                    static_cast<uint64_t>(*generation),
                    *execution_id,
                    static_cast<uint64_t>(*execution_epoch),
                    *deadline,
                    *expires_at,
                    static_cast<size_t>(*request_limit),
                    static_cast<size_t>(*response_limit),
                    payload->Clone()};
}

std::optional<Cancellation> DecodeCancellation(const base::DictValue& body) {
  const std::string* session = Identifier(body, "session_id");
  auto generation = PositiveInteger(body, "session_generation");
  const std::string* request = Identifier(body, "request_id");
  const std::string* reason = body.FindString("reason");
  if (body.size() != 4 || !session || !generation || !request || !reason ||
      reason->size() > 4096 ||
      base::TrimWhitespaceASCII(*reason, base::TRIM_ALL).empty()) {
    return std::nullopt;
  }
  return Cancellation{*session, static_cast<uint64_t>(*generation), *request};
}

std::optional<ExecutionCancellation> DecodeExecutionCancellation(
    const base::DictValue& body) {
  const std::string* session = Identifier(body, "session_id");
  auto generation = PositiveInteger(body, "session_generation");
  const std::string* workspace = Identifier(body, "workspace_id");
  const std::string* device = Identifier(body, "device_id");
  const std::string* execution = Identifier(body, "execution_id");
  auto epoch = PositiveInteger(body, "execution_epoch");
  if (body.size() != 6 || !session || !generation || !workspace || !device ||
      !execution || !epoch) {
    return std::nullopt;
  }
  return ExecutionCancellation{*session,   static_cast<uint64_t>(*generation),
                               *workspace, *device,
                               *execution, static_cast<uint64_t>(*epoch)};
}

base::ListValue EncodeCapabilities(
    const std::vector<Capability>& capabilities) {
  base::ListValue list;
  for (const auto& capability : capabilities) {
    // Only the browser's own capabilities. Desktop's legacy browser.cdp is
    // never advertised from here.
    if (capability.name != kCua && capability.name != kMessages &&
        capability.name != kBrowserControl) {
      continue;
    }
    base::ListValue operations;
    for (const auto& operation : capability.operations) {
      operations.Append(operation);
    }
    base::DictValue entry;
    entry.Set("capability", capability.name);
    entry.Set("generation", static_cast<double>(capability.generation));
    entry.Set("operations", std::move(operations));
    entry.Set("max_request_bytes",
              static_cast<double>(capability.max_request_bytes));
    entry.Set("max_response_bytes",
              static_cast<double>(capability.max_response_bytes));
    entry.Set("max_in_flight", capability.max_in_flight);
    list.Append(std::move(entry));
  }
  return list;
}

std::string Encode(std::string_view type, base::DictValue body) {
  base::DictValue message;
  message.Set("type", type);
  message.Set("body", std::move(body));
  return base::WriteJsonWithOptions(message,
                                    base::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION)
      .value_or(std::string());
}

}  // namespace

std::optional<ServerMessage> DecodeServerMessage(std::string_view json,
                                                 int64_t now_ms) {
  if (json.size() > kMaxServerMessageBytes) {
    return std::nullopt;
  }
  auto message = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!message || message->size() != 2) {
    return std::nullopt;
  }
  const std::string* type = message->FindString("type");
  base::DictValue* body = message->FindDict("body");
  if (!type || !body) {
    return std::nullopt;
  }
  if (*type == "session_accepted") {
    return DecodeSession(*body);
  }
  if (*type == "invoke") {
    return DecodeInvocation(*body, now_ms);
  }
  if (*type == "cancel") {
    return DecodeCancellation(*body);
  }
  if (*type == "execution_cancel") {
    return DecodeExecutionCancellation(*body);
  }
  return std::nullopt;
}

bool IsOperationToken(std::string_view token) {
  return !token.empty() && token.size() <= kMaxIdentifierBytes &&
         std::ranges::all_of(token, [](char c) {
           return base::IsAsciiLower(c) || base::IsAsciiDigit(c) || c == '.' ||
                  c == '_' || c == '-' || c == ':';
         });
}

bool CanDispatch(const Invocation& invocation,
                 const Session& session,
                 std::string_view device_id,
                 std::string_view workspace_id,
                 const Capability& capability) {
  return (capability.name == kCua || capability.name == kMessages ||
          capability.name == kBrowserControl) &&
         !invocation.execution_id.empty() && invocation.execution_epoch > 0 &&
         invocation.session_id == session.id &&
         invocation.session_generation == session.generation &&
         invocation.device_id == device_id &&
         invocation.workspace_id == workspace_id &&
         invocation.capability == capability.name &&
         invocation.capability_generation == capability.generation &&
         invocation.max_request_bytes <= capability.max_request_bytes &&
         invocation.max_response_bytes <= capability.max_response_bytes &&
         std::ranges::find(capability.operations, invocation.operation) !=
             capability.operations.end();
}

bool IsSameInFlightOperation(const Invocation& left, const Invocation& right) {
  return left.session_id == right.session_id &&
         left.session_generation == right.session_generation &&
         left.device_id == right.device_id &&
         left.workspace_id == right.workspace_id &&
         left.execution_id == right.execution_id &&
         left.execution_epoch == right.execution_epoch &&
         left.capability == right.capability &&
         left.capability_generation == right.capability_generation &&
         left.operation == right.operation &&
         left.idempotency_key == right.idempotency_key;
}

std::string EncodeHello(std::string_view device_id,
                        std::string_view workspace_id,
                        std::string_view client_version,
                        std::string_view instance_id,
                        const std::vector<Capability>& capabilities) {
  base::DictValue body;
  body.Set("protocol_version", kProtocolVersion);
  body.Set("device_id", device_id);
  body.Set("workspace_id", workspace_id);
  body.Set("client_version", client_version);
  body.Set("client_instance_id", instance_id);
  body.Set("capabilities", EncodeCapabilities(capabilities));
  return Encode("hello", std::move(body));
}

std::string EncodeHeartbeat(const Session& session, int64_t now_ms) {
  base::DictValue body;
  body.Set("session_id", session.id);
  body.Set("session_generation", static_cast<double>(session.generation));
  body.Set("sent_at_ms", static_cast<double>(now_ms));
  return Encode("heartbeat", std::move(body));
}

std::string EncodeCapabilityUpdate(
    const Session& session,
    const std::vector<Capability>& capabilities) {
  base::DictValue body;
  body.Set("session_id", session.id);
  body.Set("session_generation", static_cast<double>(session.generation));
  body.Set("capabilities", EncodeCapabilities(capabilities));
  return Encode("capability_update", std::move(body));
}

std::string EncodeResult(const Invocation& invocation,
                         std::optional<base::Value> payload,
                         std::string_view error_code) {
  base::DictValue body;
  body.Set("session_id", invocation.session_id);
  body.Set("session_generation",
           static_cast<double>(invocation.session_generation));
  body.Set("request_id", invocation.request_id);
  if (payload) {
    const auto json = base::WriteJson(*payload);
    if (json && json->size() <= invocation.max_response_bytes) {
      body.Set("status", "succeeded");
      body.Set("payload", std::move(*payload));
      return Encode("result", std::move(body));
    }
    error_code = "capability_response_too_large";
  }
  const bool deadline_passed = error_code == kDeadlineExceeded;
  body.Set("status", deadline_passed ? "cancelled" : "unavailable");
  base::DictValue error;
  error.Set("code", error_code);
  error.Set("message", "The local host could not complete this request");
  error.Set("retryable",
            !deadline_passed && error_code != "capability_response_too_large");
  body.Set("error", std::move(error));
  return Encode("result", std::move(body));
}

}  // namespace magican::edge
