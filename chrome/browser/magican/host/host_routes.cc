// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes.h"

#include <algorithm>
#include <cstdint>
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
#include "chrome/browser/magican/host/host_gateway_server.h"
#include "chrome/common/magican_ui_origin.h"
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
  GURL url(raw.empty() ? chrome::kMagicianEngineOrigin : raw);
  if (raw.empty() && settings.magician_port != chrome::kMagicianEnginePort) {
    const std::string port = std::to_string(settings.magician_port);
    GURL::Replacements override_port;
    override_port.SetPortStr(port);
    url = url.ReplaceComponents(override_port);
  }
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

std::string HealthBody() {
  base::DictValue body;
  body.Set("status", "ok");
  return Json(body);
}

std::string RuntimeBody(std::string_view engine,
                        [[maybe_unused]] uint16_t magicutor_port) {
  base::DictValue body;
  body.Set("schemaVersion", 1);
  body.Set("magicianApiBase", std::string(engine) + "/api/magician/v2");
  body.Set("magicianHealthUrl", std::string(engine) + "/health");
#if BUILDFLAG(IS_LINUX)
  const std::string port = std::to_string(magicutor_port);
  body.Set("magicutorApiBase", "http://127.0.0.1:" + port);
  body.Set("magicutorBridgeUrl", "ws://127.0.0.1:" + port + "/bridge/native");
#endif
  return Json(body);
}

std::string StatusBody(const settings::RouteSettings& settings) {
  base::DictValue gateway;
  gateway.Set("enabled", settings.gateway_enabled);
#if BUILDFLAG(IS_MAC)
  const std::string local_url = std::string("http://") + kHostGatewayBindHost +
                                ":" + std::to_string(kHostGatewayPort);
  gateway.Set("bind_host", kHostGatewayBindHost);
  gateway.Set("port", static_cast<int>(kHostGatewayPort));
  gateway.Set("local_url", local_url);
  gateway.Set("runtime_url", settings.runtime_url_uses_local_address
                                 ? local_url
                                 : settings.runtime_url);
#else
  gateway.Set("bind_host", settings.bind_host);
  gateway.Set("port", settings.gateway_port);
  gateway.Set("local_url", settings.local_url);
  gateway.Set("runtime_url", settings.runtime_url);
#endif
  const GURL ui_origin = chrome::GetMagicanUiOrigin();
  gateway.Set("ui_url", url::Origin::Create(ui_origin).Serialize());
  gateway.Set("app_url", ui_origin.Resolve("/home").spec());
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
    if (!engine) {
      return Fail(503, "Service Unavailable", "runtime endpoints unavailable");
    }
#if BUILDFLAG(IS_LINUX)
    if (settings->magicutor_port == 0) {
      return Fail(503, "Service Unavailable", "runtime endpoints unavailable");
    }
#endif
    return Ok(RuntimeBody(*engine, settings->magicutor_port));
  }
  if (method == "GET" &&
      (path == "/host/status" || path == "/host/presence/status")) {
    if (!settings) {
      return Fail(503, "Service Unavailable", "host settings unavailable");
    }
    return Ok(StatusBody(*settings));
  }
#if BUILDFLAG(IS_MAC)
  if (method == "GET" && (path == "/host/presence/start" ||
                          path == "/host/presence/stop" ||
                          path == "/host/presence/restart")) {
    return Fail(405, "Method Not Allowed", "use POST for process mutations");
  }
#endif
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
