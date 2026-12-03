// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/notreached.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "build/build_config.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::host {
namespace {

std::string Json(const base::DictValue& value) {
  return base::WriteJson(value).value_or("{}");
}

std::string Json(const base::ListValue& value) {
  return base::WriteJson(value).value_or("{}");
}

std::string Word(std::string_view word) {
  if (word == "granted" || word == "missing" || word == "unknown") {
    return std::string(word);
  }
  return "unknown";
}

std::string RestrictiveGrant(std::string_view desktop,
                             std::string_view browser) {
  if (desktop == "missing" || browser == "missing") {
    return "missing";
  }
  return desktop == "granted" && browser == "granted" ? "granted" : "unknown";
}

void AddRow(base::ListValue* rows,
            std::string_view key,
            std::string_view state) {
  base::DictValue row;
  row.Set("key", key);
  row.Set("state", Word(state));
  rows->Append(std::move(row));
}

std::string Trimmed(std::string_view value) {
  return base::UTF16ToUTF8(
      base::TrimWhitespace(base::UTF8ToUTF16(value), base::TRIM_ALL));
}

std::string StripTrailingSlashes(std::string value) {
  while (!value.empty() && value.back() == '/') {
    value.pop_back();
  }
  return value;
}

std::optional<std::string> EngineBase(const settings::RouteSettings& settings) {
  const std::string raw =
      StripTrailingSlashes(Trimmed(settings.engine_base_url));
  const GURL url(raw.empty() ? "http://127.0.0.1:" +
                                   std::to_string(settings.magician_port)
                             : raw);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !url.has_host() ||
      url.has_username() || url.has_password() || url.path() != "/" ||
      url.has_query() || url.has_ref() || url.EffectiveIntPort() <= 0) {
    return std::nullopt;
  }
  const std::string_view host = url.HostNoBracketsPiece();
  if (url.SchemeIs("http") && host != "127.0.0.1" && host != "localhost") {
    return std::nullopt;
  }
  return url::Origin::Create(url).Serialize();
}

std::string AppUrl(const settings::RouteSettings& settings) {
  std::string base = Trimmed(settings.ui_url);
  if (base.empty()) {
    base = "http://127.0.0.1:5173";
  }
  base = StripTrailingSlashes(std::move(base));
  for (const char* suffix : {"/today", "/home", "/desk"}) {
    if (base.size() >= std::char_traits<char>::length(suffix) &&
        base.ends_with(suffix)) {
      base.resize(base.size() - std::char_traits<char>::length(suffix));
      break;
    }
  }
  return base + "/home";
}

std::string HealthBody() {
  base::DictValue body;
  body.Set("status", "ok");
  return Json(body);
}

std::string RuntimeBody(const settings::RouteSettings& settings,
                        std::string_view engine) {
  const std::string magicutor =
      "http://127.0.0.1:" + std::to_string(settings.magicutor_port);
  base::DictValue body;
  body.Set("schemaVersion", 1);
  body.Set("magicianApiBase", std::string(engine) + "/api/magician/v2");
  body.Set("magicianHealthUrl", std::string(engine) + "/health");
  body.Set("magicutorApiBase", magicutor);
  body.Set("magicutorBridgeUrl",
           "ws://127.0.0.1:" + std::to_string(settings.magicutor_port) +
               "/bridge/native");
  return Json(body);
}

std::string StatusBody(const settings::RouteSettings& settings) {
  base::DictValue gateway;
  gateway.Set("enabled", settings.gateway_enabled);
  gateway.Set("bind_host", settings.bind_host);
  gateway.Set("port", settings.gateway_port);
  gateway.Set("local_url", settings.local_url);
  gateway.Set("runtime_url", settings.runtime_url);
  gateway.Set("ui_url", settings.ui_url);
  gateway.Set("app_url", AppUrl(settings));
  base::DictValue body;
  body.Set("gateway", std::move(gateway));
#if BUILDFLAG(IS_LINUX)
  // The macOS body stays as Tauri wrote it. Linux names its platform, as
  // the desktop's automation status does.
  body.Set("platform", "linux");
#endif
  return Json(body);
}

constexpr std::pair<std::string_view, std::string PermissionWords::*>
    kPermissionFields[] = {
        {"microphone", &PermissionWords::microphone},
        {"input_monitoring", &PermissionWords::input_monitoring},
        {"accessibility", &PermissionWords::accessibility},
        {"speech_recognition", &PermissionWords::speech_recognition},
        {"full_disk_access", &PermissionWords::full_disk_access},
        {"automation_messages", &PermissionWords::automation_messages},
        {"screen_recording", &PermissionWords::screen_recording},
        {"cua_driver", &PermissionWords::cua_driver},
};

std::string PermissionsBody(const PermissionWords& permissions) {
  base::ListValue rows;
  for (const auto& [key, field] : kPermissionFields) {
    AddRow(&rows, key, permissions.*field);
  }
  return Json(rows);
}

RouteReply Ok(std::string body) {
  RouteReply reply;
  reply.body = std::move(body);
  return reply;
}

RouteReply Fail(int status, std::string_view reason, std::string_view error) {
  RouteReply reply;
  reply.status = status;
  reply.reason = std::string(reason);
  base::DictValue body;
  body.Set("ok", false);
  body.Set("error", error);
  reply.body = Json(body);
  return reply;
}

bool PathBytesAreVisible(std::string_view path) {
  return std::ranges::all_of(
      path, [](unsigned char c) { return c >= 0x20 && c != 0x7f; });
}

}  // namespace

BrowserPermissionRows BrowserOwnedPermissionRows(CheckedRouteFn is_checked) {
  return {
      .screen_recording = is_checked("POST", "/host/screen/capture"),
      .full_disk_access = is_checked("POST", "/host/imessage/query"),
      .speech_recognition = is_checked("POST", "/host/speech/transcribe"),
  };
}

PermissionWords MergePermissionWords(PermissionWords desktop,
                                     const PermissionWords& browser,
                                     BrowserPermissionRows browser_rows) {
  if (browser_rows.screen_recording) {
    // Desktop still captures Contextual Assist screenshots.
    desktop.screen_recording =
        RestrictiveGrant(desktop.screen_recording, browser.screen_recording);
  }
  if (browser_rows.full_disk_access) {
    // Desktop still reads Messages for its container relay and Edge routes.
    desktop.full_disk_access =
        RestrictiveGrant(desktop.full_disk_access, browser.full_disk_access);
  }
  if (browser_rows.speech_recognition) {
    // The separately checked speech status is served by the signed child.
    // This aggregate has no child status source yet.
    desktop.speech_recognition =
        RestrictiveGrant(desktop.speech_recognition, "unknown");
  }
  // Voice and Assist need the accessory's grant, and CUA needs the driver's.
  // The browser's own grant never stands in for those identities.
  return desktop;
}

std::optional<PermissionWords> ParseDesktopPermissionReply(
    std::string_view response) {
  // This is the fixed HTTP framing written by Desktop's gateway write_json.
  constexpr std::string_view kPrefix =
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ";
  constexpr std::string_view kHeaderEnd = "\r\nConnection: close\r\n\r\n";
  if (!response.starts_with(kPrefix)) {
    return std::nullopt;
  }
  response.remove_prefix(kPrefix.size());
  const size_t length_end = response.find("\r\n");
  size_t body_size = 0;
  if (length_end == std::string_view::npos ||
      !base::StringToSizeT(response.substr(0, length_end), &body_size)) {
    return std::nullopt;
  }
  response.remove_prefix(length_end);
  if (!response.starts_with(kHeaderEnd)) {
    return std::nullopt;
  }
  response.remove_prefix(kHeaderEnd.size());
  if (response.size() != body_size) {
    return std::nullopt;
  }
  const auto rows = base::JSONReader::ReadList(response, base::JSON_PARSE_RFC);
  if (!rows || rows->size() != std::size(kPermissionFields)) {
    return std::nullopt;
  }
  PermissionWords words;
  std::set<std::string_view> seen;
  for (const base::Value& row : *rows) {
    const base::DictValue* item = row.GetIfDict();
    const std::string* key = item ? item->FindString("key") : nullptr;
    const std::string* state = item ? item->FindString("state") : nullptr;
    if (!key || !state) {
      return std::nullopt;
    }
    const auto* field =
        std::ranges::find(kPermissionFields, std::string_view(*key),
                          [](const auto& entry) { return entry.first; });
    if (field == std::end(kPermissionFields) || !seen.insert(*key).second) {
      return std::nullopt;
    }
    words.*(field->second) = Word(*state);
  }
  return words;
}

std::optional<RouteReply> ReplyForAppOpen(std::string_view method,
                                          std::string_view path,
                                          std::string_view body,
                                          OpenAppPathFn open) {
  if (method != "POST" || path != "/host/app/open") {
    return std::nullopt;
  }
  constexpr size_t kMaxAppOpenPathBytes = 2048;
  const std::optional<base::DictValue> request =
      base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const std::string* raw = request ? request->FindString("path") : nullptr;
  if (!request || !raw) {
    return Fail(400, "Bad Request", "invalid app-open payload");
  }
  const std::string opened =
      std::string(base::TrimWhitespaceASCII(*raw, base::TRIM_ALL));
  if (opened.empty()) {
    return Fail(400, "Bad Request", "empty path");
  }
  if (opened.size() > kMaxAppOpenPathBytes || !PathBytesAreVisible(opened)) {
    return Fail(400, "Bad Request", "invalid app-open payload");
  }
  switch (open ? open(opened) : AppOpenResult::kShellAbsent) {
    case AppOpenResult::kPosted: {
      base::DictValue ok;
      ok.Set("ok", true);
      return Ok(Json(ok));
    }
    case AppOpenResult::kRefused: {
      // The route's usual error envelope with a fixed message: no detail of
      // why, so the route is not an oracle.
      return Fail(400, "Bad Request", "refused");
    }
    case AppOpenResult::kShellAbsent:
      return Fail(503, "Service Unavailable",
                  "The attention shell is not running");
  }
  NOTREACHED();
}

std::optional<RouteReply> ReplyForPendingApprovals(
    std::string_view method,
    std::string_view path,
    std::string_view body,
    ReportPendingApprovalsFn report) {
  if (method != "POST" || path != "/host/app/pending-approvals") {
    return std::nullopt;
  }
  constexpr int kMaxPendingApprovals = 1000000;
  const std::optional<base::DictValue> request =
      base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  const std::optional<int> count =
      request ? request->FindInt("count") : std::nullopt;
  if (!count || *count < 0 || *count > kMaxPendingApprovals) {
    return Fail(400, "Bad Request", "invalid pending-approvals payload");
  }
  switch (report ? report(static_cast<unsigned int>(*count))
                 : AppOpenResult::kShellAbsent) {
    case AppOpenResult::kPosted: {
      base::DictValue ok;
      ok.Set("ok", true);
      return Ok(Json(ok));
    }
    case AppOpenResult::kRefused:
      return Fail(400, "Bad Request", "refused");
    case AppOpenResult::kShellAbsent:
      return Fail(503, "Service Unavailable",
                  "The attention shell is not running");
  }
  NOTREACHED();
}

std::optional<RouteReply> ReplyForRoute(
    std::string_view method,
    std::string_view path,
    bool peer_is_loopback,
    const std::optional<settings::RouteSettings>& settings,
    const PermissionWords& permissions) {
  if (method == "GET" && path == "/health") {
    return Ok(HealthBody());
  }
  if (method == "GET" && path == "/host/runtime/endpoints") {
    const auto engine = settings ? EngineBase(*settings) : std::nullopt;
    if (!engine || settings->magicutor_port == 0) {
      return Fail(503, "Service Unavailable", "runtime endpoints unavailable");
    }
    return Ok(RuntimeBody(*settings, *engine));
  }
  if (method == "GET" &&
      (path == "/host/status" || path == "/host/presence/status")) {
    if (!settings) {
      return Fail(503, "Service Unavailable", "host settings unavailable");
    }
    return Ok(StatusBody(*settings));
  }
  if (method == "GET" && path == "/host/permissions/status") {
    if (!peer_is_loopback) {
      RouteReply reply;
      reply.status = 403;
      reply.reason = "Forbidden";
      base::DictValue body;
      body.Set("ok", false);
      body.Set("error", "Permission status is available to local setup only");
      reply.body = Json(body);
      return reply;
    }
    return Ok(PermissionsBody(permissions));
  }
  return std::nullopt;
}

}  // namespace magican::host
