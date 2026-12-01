// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/host/host_routes.h"

#include <algorithm>
#include <string>
#include <utility>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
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
  const std::string raw = Trimmed(settings.engine_base_url);
  const GURL url(raw.empty() ? "http://127.0.0.1:" +
                                   std::to_string(settings.magician_port)
                             : raw);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !url.has_host() ||
      url.has_username() || url.has_password() || url.path() != "/" ||
      url.has_query() || url.has_ref() || url.EffectiveIntPort() <= 0) {
    return std::nullopt;
  }
  const std::string_view host = url.HostNoBracketsPiece();
  if (url.SchemeIs("http") && host != "127.0.0.1" && host != "localhost" &&
      host != "::1") {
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
  return Json(body);
}

std::string PermissionsBody(const PermissionWords& permissions) {
  base::ListValue rows;
  AddRow(&rows, "microphone", permissions.microphone);
  AddRow(&rows, "input_monitoring", permissions.input_monitoring);
  AddRow(&rows, "accessibility", permissions.accessibility);
  AddRow(&rows, "speech_recognition", permissions.speech_recognition);
  AddRow(&rows, "full_disk_access", permissions.full_disk_access);
  AddRow(&rows, "automation_messages", permissions.automation_messages);
  AddRow(&rows, "screen_recording", permissions.screen_recording);
  AddRow(&rows, "cua_driver", permissions.cua_driver);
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
  if (!open || !open(opened)) {
    return Fail(503, "Service Unavailable",
                "The attention shell is not running");
  }
  base::DictValue ok;
  ok.Set("ok", true);
  return Ok(Json(ok));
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
