// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/credential/credential_request.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "url/gurl.h"

namespace magican::credential {

namespace {

constexpr char kMalformed[] = "credential request is malformed";
constexpr char kTooLarge[] = "credential request is too large";
constexpr char kBadUrl[] = "The Magican API URL is invalid";
constexpr char kOutside[] =
    "Refusing a desktop request outside the selected Magican API";
constexpr char kBadMethod[] =
    "The Magican API method is not allowed from Desktop";
constexpr char kRequestTooLarge[] =
    "The Desktop API request exceeds its size limit";
constexpr char kResponseTooLarge[] =
    "The Magican API response exceeds the Desktop size limit";
constexpr char kUnreachable[] = "Desktop could not reach the Magican API";
constexpr char kSetupRequired[] =
    "This Magican server's setup token is required";
constexpr char kSetupUnreadable[] =
    "The Desktop setup credential could not be read";
constexpr char kRemote[] = "Remote Magican authentication is unavailable";
constexpr char kRedirect[] = "The Magican API redirect was not followed";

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
  // `session_encoded`, `setup_encoded`, and `account` are the raw-secret and
  // client-chosen-account paths. They are malformed, not optional fields.
  return key == "op" || key == "method" || key == "url" || key == "origin" ||
         key == "headers" || key == "body" || key == "admin" ||
         key == "read_session" || key == "read_setup";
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
    std::string_view account,
    SessionSource& sessions) {
  if (!read_session) {
    return base::ok(std::optional<std::string>());
  }
  base::expected<std::optional<std::string>, std::string> blob =
      sessions.Read(kEngineSessionService, account);
  if (!blob.has_value()) {
    // An ACL refusal is not a missing session. A prompt already in
    // progress is not an ACL refusal either. Neither fetch is sent.
    // Any other store failure still sends without a bearer.
    if (blob.error() == kAuthorizationRequired ||
        blob.error() == kKeychainBusy) {
      return base::unexpected(std::string(blob.error()));
    }
    return base::ok(std::optional<std::string>());
  }
  if (!blob->has_value()) {
    return base::ok(std::optional<std::string>());
  }
  base::expected<std::optional<std::string>, std::string> token =
      DecodeEngineSession(origin, **blob);
  Wipe(&**blob);
  // A stored blob for another origin is not attached and does not fetch.
  if (!token.has_value()) {
    return base::unexpected(token.error());
  }
  return token;
}

base::expected<std::optional<std::string>, std::string> LoadSetup(
    const ApiOrigin& origin,
    bool admin,
    std::string_view account,
    SessionSource& sessions) {
  if (!admin) {
    return base::ok(std::optional<std::string>());
  }
  base::expected<std::optional<std::string>, std::string> read =
      sessions.Read(kSetupAdminService, account);
  if (!read.has_value()) {
    if (read.error() == kAuthorizationRequired ||
        read.error() == kKeychainBusy) {
      return base::unexpected(std::string(read.error()));
    }
    return base::unexpected(std::string(kSetupUnreadable));
  }
  if (!read->has_value()) {
    return base::unexpected(std::string(kSetupRequired));
  }
  std::string blob = std::move(**read);
  base::expected<std::string, std::string> token =
      DecodeSetupToken(origin, blob);
  Wipe(&blob);
  if (!token.has_value()) {
    return base::unexpected(token.error());
  }
  return base::ok(std::optional<std::string>(std::move(*token)));
}

std::string HandleFetch(const base::DictValue& request,
                        SessionSource& sessions,
                        FetchTransport& transport,
                        std::string_view pinned_login_url = {}) {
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
  const std::optional<bool> admin =
      OptionalBool(request, "admin", &admin_present);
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
  // admin with an explicit false, or a setup read without admin, contradicts
  // the broker. An absent read_setup on an admin fetch still loads setup.
  if ((*admin && read_setup_present && !*read_setup) ||
      (!*admin && *read_setup)) {
    return ErrorJson(kMalformed);
  }
  const bool load_setup = *admin && (!read_setup_present || *read_setup);
  // The engine session keeps the port. Setup hashes the WHATWG origin,
  // which omits a default port, matching Desktop's stored account.
  const std::string session_account = EngineKeychainAccount(*origin);
  const std::string setup_account = SetupKeychainAccount(*origin);
  if (*read_session && !IsKeychainAccount(session_account)) {
    return ErrorJson(kMalformed);
  }
  if (load_setup && !IsKeychainAccount(setup_account)) {
    return ErrorJson(kMalformed);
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

  base::expected<std::optional<std::string>, std::string> bearer =
      LoadSession(*origin, *read_session, session_account, sessions);
  if (!bearer.has_value()) {
    return ErrorJson(bearer.error());
  }
  base::expected<std::optional<std::string>, std::string> setup =
      LoadSetup(*origin, load_setup, setup_account, sessions);
  if (!setup.has_value()) {
    if (bearer->has_value()) {
      Wipe(&**bearer);
    }
    return ErrorJson(setup.error());
  }

  OutboundHttp outbound;
  outbound.method = *method;
  // The policy check above and the custody lookup use the selected origin.
  // Only the native sign-in entry can supply a separate wire destination.
  outbound.url =
      pinned_login_url.empty() ? *url : std::string(pinned_login_url);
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

std::optional<AppsOwnerOperation> ParseAppsOwnerOperation(
    std::string_view name) {
  constexpr std::pair<std::string_view, AppsOwnerOperation> operations[] = {
      {"macos_pairing_propose", AppsOwnerOperation::kMacosPairingPropose},
      {"macos_pairing_attest", AppsOwnerOperation::kMacosPairingAttest},
      {"macos_pairing_status", AppsOwnerOperation::kMacosPairingStatus},
      {"macos_pairing_revoke", AppsOwnerOperation::kMacosPairingRevoke},
      {"macos_pairing_finalize", AppsOwnerOperation::kMacosPairingFinalize},
      {"android_owner_status", AppsOwnerOperation::kAndroidOwnerStatus},
      {"macos_action", AppsOwnerOperation::kMacosAction},
      {"macos_cancel", AppsOwnerOperation::kMacosCancel},
      {"macos_status", AppsOwnerOperation::kMacosStatus},
      {"macos_stop", AppsOwnerOperation::kMacosStop},
  };
  for (const auto& [label, operation] : operations) {
    if (name == label) {
      return operation;
    }
  }
  return std::nullopt;
}

// One Settings action, one item. The read may prompt. The blob is wiped
// here and is not part of the reply.
std::string HandleAuthorize(const base::DictValue& request,
                            SessionSource& sessions) {
  const std::string* origin_text = request.FindString("origin");
  const std::string* item = request.FindString("item");
  if (!origin_text || !item) {
    return ErrorJson(kMalformed);
  }
  if (*item != "engine_session" && *item != "setup_admin") {
    return ErrorJson(kMalformed);
  }
  const std::optional<ApiOrigin> origin = ParseApiOrigin(*origin_text);
  if (!origin) {
    return ErrorJson(kBadUrl);
  }
  const bool setup = *item == "setup_admin";
  const std::string account =
      setup ? SetupKeychainAccount(*origin) : EngineKeychainAccount(*origin);
  if (!IsKeychainAccount(account)) {
    return ErrorJson(kMalformed);
  }
  const char* service = setup ? kSetupAdminService : kEngineSessionService;
  base::expected<std::optional<std::string>, std::string> blob =
      sessions.Authorize(service, account);
  if (!blob.has_value()) {
    return ErrorJson(blob.error());
  }
  if (!blob->has_value()) {
    return ErrorJson(setup ? std::string(kSetupRequired)
                           : std::string("The desktop session is not in the "
                                         "login keychain"));
  }
  std::string raw = std::move(**blob);
  std::string error;
  if (setup) {
    base::expected<std::string, std::string> decoded =
        DecodeSetupToken(*origin, raw);
    if (!decoded.has_value()) {
      error = decoded.error();
    } else {
      Wipe(&*decoded);
    }
  } else {
    base::expected<std::optional<std::string>, std::string> decoded =
        DecodeEngineSession(*origin, raw);
    if (!decoded.has_value()) {
      error = decoded.error();
    } else if (decoded->has_value()) {
      Wipe(&**decoded);
    }
  }
  Wipe(&raw);
  if (!error.empty()) {
    return ErrorJson(error);
  }
  base::DictValue dict;
  dict.Set("authorized", true);
  dict.Set("ok", true);
  std::optional<std::string> json = base::WriteJsonWithOptions(
      dict, base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION);
  if (!json || json->size() > kMaxResponseFrameBytes) {
    return ErrorJson(kMalformed);
  }
  return *json;
}

bool IsLoopbackHost(std::string_view host) {
  return host == "127.0.0.1" || host == "localhost" || host == "::1";
}

bool IsSetupTokenFamily(std::string_view path) {
  constexpr std::string_view kFamily = "/api/magician/v2/secrets/setup-token";
  return path == kFamily || base::StartsWith(path, std::string(kFamily) + "/");
}

// `%2f` stays a single segment in GURL. A server that decodes it can
// still land on the setup-token family, so the page check collapses
// that spelling before it allows the call. `%25` unwraps first, so a
// nested `%252f` becomes a slash inside the four passes. The outbound
// URL stays the original spec.
std::string DecodeEncodedSlashes(std::string path) {
  for (int pass = 0; pass < 4; ++pass) {
    std::string next;
    next.reserve(path.size());
    bool changed = false;
    for (size_t i = 0; i < path.size();) {
      const bool marked =
          i + 2 < path.size() && path[i] == '%' && path[i + 1] == '2';
      const char third = marked ? path[i + 2] : '\0';
      if (marked && (third == 'f' || third == 'F')) {
        next.push_back('/');
        changed = true;
        i += 3;
        continue;
      }
      if (marked && third == '5') {
        next.push_back('%');
        changed = true;
        i += 3;
        continue;
      }
      next.push_back(path[i]);
      ++i;
    }
    path = std::move(next);
    if (!changed) {
      break;
    }
  }
  return path;
}

bool EncodedSlashReachesSetupToken(const GURL& url, const ApiOrigin& selected) {
  const std::string decoded = DecodeEncodedSlashes(std::string(url.path()));
  if (decoded == url.path()) {
    return false;
  }
  const std::string rebuilt = CanonicalEngineOrigin(selected) + decoded;
  const GURL collapsed{std::string_view(rebuilt)};
  return collapsed.is_valid() && IsSetupTokenFamily(collapsed.path());
}

bool CopyBoolField(const base::DictValue& from,
                   base::DictValue& to,
                   std::string_view key) {
  if (!from.contains(key)) {
    return true;
  }
  const std::optional<bool> value = from.FindBool(key);
  if (!value) {
    return false;
  }
  to.Set(key, *value);
  return true;
}

}  // namespace

std::optional<AppsOwnerRequest> ParseAppsOwnerRequest(base::DictValue request) {
  const auto* op = request.FindString("op");
  const auto* name = request.FindString("operation");
  auto* body = request.FindString("body");
  if (request.size() != 3 || !op || *op != "apps_owner" || !name || !body ||
      body->size() > kMaxAppsOwnerRequestBody) {
    return std::nullopt;
  }
  const auto operation = ParseAppsOwnerOperation(*name);
  if (!operation ||
      (body->empty() && *operation != AppsOwnerOperation::kMacosStatus &&
       *operation != AppsOwnerOperation::kMacosStop)) {
    return std::nullopt;
  }
  return AppsOwnerRequest{*operation, std::move(*body)};
}

std::string EncodeAppsOwnerReply(const AppsOwnerReply& reply) {
  if (reply.status < 200 || reply.status > 599 ||
      reply.body_json.size() > kMaxAppsOwnerResponseBody ||
      !base::JSONReader::Read(reply.body_json, base::JSON_PARSE_RFC)) {
    return ErrorJson("Native Apps owner reply invalid");
  }
  // Embed the exact typed JSON. This keeps signature-bearing 64-bit numbers
  // intact and avoids granting the fetch broker a larger response cap.
  return base::StrCat({R"({"ok":true,"status":)",
                       base::NumberToString(reply.status), R"(,"body":)",
                       reply.body_json, "}"});
}

std::string HandleCredentialRequest(const base::DictValue& request,
                                    SessionSource& sessions,
                                    FetchTransport& transport,
                                    TccStatusSource& tcc) {
  const std::string* op = request.FindString("op");
  if (!op || (*op != "fetch" && *op != "status" && *op != "authorize")) {
    return ErrorJson(kMalformed);
  }
  for (const auto [key, value] : request) {
    (void)value;
    if (*op == "status") {
      if (key != "op") {
        return ErrorJson(kMalformed);
      }
    } else if (*op == "authorize") {
      if (key != "op" && key != "origin" && key != "item") {
        return ErrorJson(kMalformed);
      }
    } else if (!AllowedKey(key)) {
      return ErrorJson(kMalformed);
    }
  }
  if (*op == "status") {
    if (request.size() != 1) {
      return ErrorJson(kMalformed);
    }
    return HandleStatus(tcc);
  }
  if (*op == "authorize") {
    return HandleAuthorize(request, sessions);
  }
  return HandleFetch(request, sessions, transport);
}

std::string HandleCredentialPayload(std::string_view payload,
                                    SessionSource& sessions,
                                    FetchTransport& transport,
                                    TccStatusSource& tcc) {
  if (payload.size() > kMaxRequestFrameBytes) {
    return ErrorJson(kTooLarge);
  }
  auto request = base::JSONReader::ReadDict(payload, base::JSON_PARSE_RFC);
  if (!request) {
    return ErrorJson(kMalformed);
  }
  return HandleCredentialRequest(*request, sessions, transport, tcc);
}

std::string HandlePageBrokerFetch(const base::DictValue& request,
                                  const ApiOrigin& selected,
                                  SessionSource& sessions,
                                  FetchTransport& transport) {
  if ((selected.scheme != "http" && selected.scheme != "https") ||
      !IsLoopbackHost(selected.host) || selected.port <= 0 ||
      selected.port > 65535) {
    return ErrorJson(kRemote);
  }
  const std::string* method = request.FindString("method");
  const std::string* url_text = request.FindString("url");
  if (!method || !url_text) {
    return ErrorJson(kMalformed);
  }
  for (const auto [key, value] : request) {
    (void)value;
    if (!AllowedKey(key)) {
      return ErrorJson(kMalformed);
    }
    if (key == "op") {
      const std::string* op = request.FindString("op");
      if (!op || *op != "fetch") {
        return ErrorJson(kMalformed);
      }
    }
  }
  if (request.contains("origin")) {
    const std::string* hint = request.FindString("origin");
    const std::optional<ApiOrigin> parsed =
        hint ? ParseApiOrigin(*hint) : std::nullopt;
    if (!parsed || *parsed != selected) {
      return ErrorJson(kOutside);
    }
  }
  const GURL url{std::string_view(*url_text)};
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_ref() ||
      !IsTrustedApiUrl(url.spec(), selected) ||
      IsSetupTokenFamily(url.path()) ||
      EncodedSlashReachesSetupToken(url, selected)) {
    return ErrorJson(kOutside);
  }

  base::DictValue frame;
  frame.Set("op", "fetch");
  frame.Set("method", *method);
  frame.Set("url", url.spec());
  const std::string origin = CanonicalEngineOrigin(selected);
  frame.Set("origin", origin);
  if (!CopyBoolField(request, frame, "admin") ||
      !CopyBoolField(request, frame, "read_session") ||
      !CopyBoolField(request, frame, "read_setup")) {
    return ErrorJson(kMalformed);
  }
  if (request.contains("body")) {
    const std::string* body = request.FindString("body");
    if (!body) {
      return ErrorJson(kMalformed);
    }
    frame.Set("body", *body);
  }
  if (request.contains("headers")) {
    const base::DictValue* headers = request.FindDict("headers");
    if (!headers) {
      return ErrorJson(kMalformed);
    }
    frame.Set("headers", headers->Clone());
  }

  const std::string json = HandleFetch(frame, sessions, transport);
  const std::optional<base::DictValue> reply =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!reply) {
    return ErrorJson(kMalformed);
  }
  if (reply->FindBool("ok").value_or(false)) {
    const std::optional<int> status = reply->FindInt("status");
    // 304 is "not modified", not a new URL. Every other 3xx would move
    // the credentialed call off this response.
    if (status && *status >= 300 && *status < 400 && *status != 304) {
      return ErrorJson(kRedirect);
    }
  }
  return json;
}

base::expected<InboundHttp, std::string> FetchAndroidOwner(
    const ApiOrigin& selected,
    std::string_view route,
    std::string signed_request,
    SessionSource& sessions,
    FetchTransport& transport) {
  constexpr auto kRoutes = std::to_array<std::string_view>({
      "/native/enrollment/begin",
      "/native/enrollment/cancel",
      "/native/targets",
      "/native/review/propose",
      "/native/pending",
      "/native/receipt",
      "/native/receipt/prepare",
      "/native/recovery/challenge",
      "/native/recovery",
  });
  if ((selected.scheme != "https" && selected.scheme != "http") ||
      !IsLoopbackHost(selected.host) ||
      std::ranges::find(kRoutes, route) == kRoutes.end() ||
      signed_request.empty() ||
      signed_request.size() > kMaxAndroidOwnerBodyBytes) {
    return base::unexpected(std::string(kOutside));
  }
  const auto url = base::StrCat({CanonicalEngineOrigin(selected),
                                 "/api/magician/v2/android-apps-owner", route});
  const auto account = EngineKeychainAccount(selected);
  if (!IsTrustedApiUrl(url, selected) || !IsKeychainAccount(account)) {
    return base::unexpected(std::string(kOutside));
  }
  auto bearer = LoadSession(selected, /*read_session=*/true, account, sessions);
  if (!bearer.has_value()) {
    return base::unexpected(bearer.error());
  }
  OutboundHttp request{
      .method = "POST",
      .url = url,
      .headers = {{"content-type", "application/json"}},
      .body = std::move(signed_request),
      .has_body = true,
  };
  if (*bearer) {
    request.headers.emplace_back("authorization", "Bearer " + **bearer);
    Wipe(&**bearer);
  }
  auto response = transport.Send(request);
  for (auto& header : request.headers) {
    Wipe(&header.second);
  }
  Wipe(&request.body);
  if (!response || response->status < 200 || response->status > 599 ||
      (response->status >= 300 && response->status < 400)) {
    return base::unexpected(std::string(kUnreachable));
  }
  if (response->body.size() > kMaxAndroidOwnerBodyBytes) {
    Wipe(&response->body);
    return base::unexpected(std::string(kResponseTooLarge));
  }
  return response;
}

std::string HandleLocalEngineSignIn(const ApiOrigin& selected,
                                    std::string body,
                                    SessionSource& sessions,
                                    FetchTransport& transport,
                                    LocalEnrollmentTransport local_enrollment) {
  if ((selected.scheme != "http" && selected.scheme != "https") ||
      !IsLoopbackHost(selected.host) || selected.port <= 0 ||
      selected.port > 65535) {
    return ErrorJson(kRemote);
  }
  LocalEnrollmentResult enrollment;
  if (local_enrollment) {
    auto result = std::move(local_enrollment).Run(body);
    if (!result.has_value()) {
      Wipe(&body);
      return ErrorJson(result.error());
    }
    enrollment = std::move(*result);
    if (enrollment.reply) {
      Wipe(&body);
      return std::move(*enrollment.reply);
    }
  }

  constexpr std::string_view kLoginPath = "/api/magician/v2/auth/login";
  const std::string origin = CanonicalEngineOrigin(selected);
  std::string pinned_login_url;
  if (selected.host == "localhost") {
    // Rewriting HTTPS to an address changes which TLS identity is checked.
    // Keep hostname TLS and unresolved localhost outside this native path.
    if (selected.scheme != "http" ||
        (enrollment.verified_http_host != "127.0.0.1" &&
         enrollment.verified_http_host != "::1")) {
      Wipe(&body);
      return ErrorJson("Select a verified loopback address to sign in.");
    }
    ApiOrigin destination = selected;
    destination.host = std::move(enrollment.verified_http_host);
    pinned_login_url =
        base::StrCat({CanonicalEngineOrigin(destination), kLoginPath});
  }
  base::DictValue request;
  request.Set("method", "POST");
  request.Set("url", base::StrCat({origin, kLoginPath}));
  request.Set("origin", origin);
  request.Set("headers",
              base::DictValue().Set("content-type", "application/json"));
  request.Set("body", std::move(body));
  std::string result =
      HandleFetch(request, sessions, transport, pinned_login_url);
  Wipe(request.FindString("body"));
  return result;
}

}  // namespace magican::credential
