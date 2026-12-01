// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_request.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"

#include "base/base64.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/values.h"

namespace magican::credential {

namespace {

constexpr char kMalformed[] = "credential request is malformed";
constexpr char kTooLarge[] = "credential request is too large";
constexpr char kBadUrl[] = "The Magician API URL is invalid";
constexpr char kOutside[] =
    "Refusing a desktop request outside the selected Magician API";
constexpr char kBadMethod[] =
    "The Magician API method is not allowed from Desktop";
constexpr char kRequestTooLarge[] =
    "The Desktop API request exceeds its size limit";
constexpr char kResponseTooLarge[] =
    "The Magician API response exceeds the Desktop size limit";
constexpr char kUnreachable[] = "Desktop could not reach the Magician API";
constexpr char kSetupRequired[] =
    "This Magician server's setup token is required";
constexpr char kSetupUnreadable[] =
    "The Desktop setup credential could not be read";

std::string ErrorJson(std::string_view error) {
  base::DictValue dict;
  dict.Set("ok", false);
  dict.Set("error", error);
  std::optional<std::string> json = base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json) {
    return "{\"ok\":false,\"error\":\"credential request is malformed\"}";
  }
  return *json;
}

void Wipe(std::string* value) {
  if (!value) {
    return;
  }
  // `base::span` of an lvalue string is a mutable span of its size. Indexing
  // a raw `data()` pointer fails the unsafe-buffers check.
  std::ranges::fill(base::span(*value), '\0');
  value->clear();
}

bool AllowedKey(std::string_view key) {
  return key == "op" || key == "method" || key == "url" || key == "origin" ||
         key == "headers" || key == "body" || key == "admin" ||
         key == "session_encoded" || key == "setup_encoded" ||
         key == "read_session" || key == "read_setup" || key == "account";
}

bool HeaderValueOk(std::string_view value) {
  if (value.size() > 8192) {
    return false;
  }
  for (unsigned char c : value) {
    if (c < 0x20 || c == 0x7f) {
      return false;
    }
  }
  return true;
}

std::optional<bool> OptionalBool(const base::DictValue& dict,
                                 std::string_view key,
                                 bool* present) {
  const base::Value* value = dict.Find(key);
  if (!value) {
    *present = false;
    return false;
  }
  *present = true;
  if (!value->is_bool()) {
    return std::nullopt;
  }
  return value->GetBool();
}

const std::string* OptionalString(const base::DictValue& dict,
                                  std::string_view key,
                                  bool* present,
                                  bool* type_ok) {
  const base::Value* value = dict.Find(key);
  if (!value) {
    *present = false;
    *type_ok = true;
    return nullptr;
  }
  *present = true;
  if (!value->is_string()) {
    *type_ok = false;
    return nullptr;
  }
  *type_ok = true;
  return &value->GetString();
}

bool KeepResponseHeader(std::string_view name) {
  return name == "content-type" || name == "etag" || name == "location";
}

std::string StatusWord(std::string_view value) {
  if (value == "granted" || value == "missing" || value == "unknown") {
    return std::string(value);
  }
  return "unknown";
}

std::string HandleStatus(TccStatusSource& tcc) {
  const TccStatuses statuses = tcc.Read();
  base::DictValue permissions;
  permissions.Set("microphone", StatusWord(statuses.microphone));
  permissions.Set("accessibility", StatusWord(statuses.accessibility));
  permissions.Set("screen_recording", StatusWord(statuses.screen_recording));
  permissions.Set("full_disk_access", StatusWord(statuses.full_disk_access));
  base::DictValue dict;
  dict.Set("ok", true);
  dict.Set("permissions", std::move(permissions));
  std::optional<std::string> json = base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json || json->size() > kMaxResponseFrameBytes) {
    return ErrorJson(kMalformed);
  }
  return *json;
}

base::expected<std::optional<std::string>, std::string> LoadSession(
    const ApiOrigin& origin,
    bool read_session,
    const std::string* session_encoded,
    std::string_view account,
    SessionSource& sessions) {
  if (read_session) {
    base::expected<std::optional<std::string>, std::string> blob =
        sessions.Read(kEngineSessionService, account);
    if (!blob.has_value()) {
      // authorize() logs and still sends when the store fails.
      return base::ok(std::optional<std::string>());
    }
    if (!blob->has_value()) {
      return base::ok(std::optional<std::string>());
    }
    base::expected<std::optional<std::string>, std::string> token =
        DecodeEngineSession(origin, **blob);
    Wipe(&**blob);
    if (!token.has_value()) {
      return base::ok(std::optional<std::string>());
    }
    return token;
  }
  if (!session_encoded) {
    return base::ok(std::optional<std::string>());
  }
  return DecodeEngineSession(origin, *session_encoded);
}

base::expected<std::optional<std::string>, std::string> LoadSetup(
    const ApiOrigin& origin,
    bool admin,
    bool read_setup,
    const std::string* setup_encoded,
    std::string_view account,
    SessionSource& sessions) {
  if (!admin) {
    return base::ok(std::optional<std::string>());
  }
  std::string blob;
  bool owned = false;
  if (read_setup) {
    base::expected<std::optional<std::string>, std::string> read =
        sessions.Read(kSetupAdminService, account);
    if (!read.has_value()) {
      return base::unexpected(std::string(kSetupUnreadable));
    }
    if (!read->has_value()) {
      return base::unexpected(std::string(kSetupRequired));
    }
    blob = std::move(**read);
    owned = true;
  } else if (setup_encoded) {
    blob = *setup_encoded;
  } else {
    return base::unexpected(std::string(kSetupRequired));
  }
  base::expected<std::string, std::string> token = DecodeSetupToken(origin, blob);
  if (owned) {
    Wipe(&blob);
  }
  if (!token.has_value()) {
    return base::unexpected(token.error());
  }
  return base::ok(std::optional<std::string>(std::move(*token)));
}

std::string HandleFetch(const base::DictValue& request,
                        SessionSource& sessions,
                        FetchTransport& transport) {
  const std::string* method = request.FindString("method");
  const std::string* url = request.FindString("url");
  const std::string* origin_text = request.FindString("origin");
  if (!method || !url || !origin_text) {
    return ErrorJson(kMalformed);
  }
  const std::optional<ApiOrigin> origin = ParseApiOrigin(*origin_text);
  if (!origin) {
    return ErrorJson(kBadUrl);
  }
  if (!IsTrustedApiUrl(*url, *origin)) {
    return ErrorJson(kOutside);
  }
  if (!IsAllowedMethod(*method)) {
    return ErrorJson(kBadMethod);
  }

  bool admin_present = false;
  const std::optional<bool> admin = OptionalBool(request, "admin", &admin_present);
  if (!admin) {
    return ErrorJson(kMalformed);
  }
  bool read_session_present = false;
  const std::optional<bool> read_session =
      OptionalBool(request, "read_session", &read_session_present);
  if (!read_session) {
    return ErrorJson(kMalformed);
  }
  bool read_setup_present = false;
  const std::optional<bool> read_setup =
      OptionalBool(request, "read_setup", &read_setup_present);
  if (!read_setup) {
    return ErrorJson(kMalformed);
  }

  bool session_present = false;
  bool session_type_ok = false;
  const std::string* session_encoded =
      OptionalString(request, "session_encoded", &session_present, &session_type_ok);
  if (!session_type_ok) {
    return ErrorJson(kMalformed);
  }
  bool setup_present = false;
  bool setup_type_ok = false;
  const std::string* setup_encoded =
      OptionalString(request, "setup_encoded", &setup_present, &setup_type_ok);
  if (!setup_type_ok) {
    return ErrorJson(kMalformed);
  }
  bool account_present = false;
  bool account_type_ok = false;
  const std::string* account =
      OptionalString(request, "account", &account_present, &account_type_ok);
  if (!account_type_ok) {
    return ErrorJson(kMalformed);
  }

  if ((*read_session && session_present) || (*read_setup && setup_present)) {
    return ErrorJson(kMalformed);
  }
  if (!*admin && (setup_present || *read_setup)) {
    return ErrorJson(kMalformed);
  }
  const bool needs_account = *read_session || *read_setup;
  if (needs_account) {
    if (!account || !IsKeychainAccount(*account)) {
      return ErrorJson(kMalformed);
    }
  } else if (account_present) {
    return ErrorJson(kMalformed);
  }
  if (session_encoded && session_encoded->size() > kMaxStoredSecretBytes) {
    return ErrorJson("The saved desktop session is invalid");
  }
  if (setup_encoded && setup_encoded->size() > kMaxStoredSecretBytes) {
    return ErrorJson("The saved Desktop setup credential is invalid");
  }

  std::string body;
  bool has_body = false;
  if (const base::Value* body_value = request.Find("body")) {
    if (!body_value->is_string()) {
      return ErrorJson(kMalformed);
    }
    if (body_value->GetString().size() > kMaxRequestBodyBytes) {
      return ErrorJson(kRequestTooLarge);
    }
    body = body_value->GetString();
    has_body = true;
  }

  std::vector<std::pair<std::string, std::string>> headers;
  if (const base::Value* header_value = request.Find("headers")) {
    if (!header_value->is_dict()) {
      return ErrorJson(kMalformed);
    }
    for (const auto [key, value] : header_value->GetDict()) {
      if (!value.is_string()) {
        return ErrorJson(kMalformed);
      }
      const std::string name = base::ToLowerASCII(key);
      if (!IsAllowedCallerHeader(name)) {
        return ErrorJson("Desktop API header is not allowed: " + name);
      }
      if (!HeaderValueOk(value.GetString())) {
        return ErrorJson("Desktop API header is not allowed: " + name);
      }
      headers.emplace_back(name, value.GetString());
    }
  } else if (request.contains("headers")) {
    return ErrorJson(kMalformed);
  }

  const std::string account_text = account ? *account : std::string();
  base::expected<std::optional<std::string>, std::string> bearer = LoadSession(
      *origin, *read_session, session_encoded, account_text, sessions);
  if (!bearer.has_value()) {
    return ErrorJson(bearer.error());
  }
  base::expected<std::optional<std::string>, std::string> setup = LoadSetup(
      *origin, *admin, *read_setup, setup_encoded, account_text, sessions);
  if (!setup.has_value()) {
    if (bearer->has_value()) {
      Wipe(&**bearer);
    }
    return ErrorJson(setup.error());
  }

  OutboundHttp outbound;
  outbound.method = *method;
  outbound.url = *url;
  outbound.headers = std::move(headers);
  outbound.body = std::move(body);
  outbound.has_body = has_body;
  if (bearer->has_value()) {
    outbound.headers.emplace_back("authorization", "Bearer " + **bearer);
  }
  if (setup->has_value()) {
    outbound.headers.emplace_back(kSetupTokenHeader, **setup);
  }

  base::expected<InboundHttp, std::string> inbound = transport.Send(outbound);
  for (auto& header : outbound.headers) {
    Wipe(&header.second);
  }
  Wipe(&outbound.body);
  if (bearer->has_value()) {
    Wipe(&**bearer);
  }
  if (setup->has_value()) {
    Wipe(&**setup);
  }
  if (!inbound.has_value()) {
    return ErrorJson(kUnreachable);
  }
  if (inbound->body.size() > kMaxResponseBodyBytes) {
    Wipe(&inbound->body);
    return ErrorJson(kResponseTooLarge);
  }
  if (inbound->status < 100 || inbound->status > 599) {
    Wipe(&inbound->body);
    return ErrorJson(kUnreachable);
  }

  base::DictValue response_headers;
  for (const auto& [name, value] : inbound->headers) {
    const std::string lower = base::ToLowerASCII(name);
    if (!KeepResponseHeader(lower) || !HeaderValueOk(value)) {
      continue;
    }
    response_headers.Set(lower, value);
  }

  base::DictValue dict;
  dict.Set("ok", true);
  dict.Set("status", inbound->status);
  dict.Set("headers", std::move(response_headers));
  if (base::IsStringUTF8(inbound->body)) {
    dict.Set("body", inbound->body);
  } else {
    dict.Set("body", base::Base64Encode(inbound->body));
    dict.Set("body_encoding", "base64");
  }
  Wipe(&inbound->body);
  std::optional<std::string> json = base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json || json->size() > kMaxResponseFrameBytes) {
    return ErrorJson(kResponseTooLarge);
  }
  return *json;
}

}  // namespace

std::string HandleCredentialPayload(std::string_view payload,
                                    SessionSource& sessions,
                                    FetchTransport& transport,
                                    TccStatusSource& tcc) {
  if (payload.size() > kMaxRequestFrameBytes) {
    return ErrorJson(kTooLarge);
  }
  std::optional<base::DictValue> request =
      base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC);
  if (!request) {
    return ErrorJson(kMalformed);
  }
  const std::string* op = request->FindString("op");
  if (!op || (*op != "fetch" && *op != "status")) {
    return ErrorJson(kMalformed);
  }
  for (const auto [key, value] : *request) {
    (void)value;
    if (*op == "status") {
      if (key != "op") {
        return ErrorJson(kMalformed);
      }
    } else if (!AllowedKey(key)) {
      return ErrorJson(kMalformed);
    }
  }
  if (*op == "status") {
    if (request->size() != 1) {
      return ErrorJson(kMalformed);
    }
    return HandleStatus(tcc);
  }
  return HandleFetch(*request, sessions, transport);
}

}  // namespace magican::credential
