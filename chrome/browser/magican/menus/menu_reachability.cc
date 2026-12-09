// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/menu_reachability.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/time/time.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "base/files/file_util.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#endif
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/credential/credential_mac.h"
#endif
#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/credential/credential_fetch_loader.h"
#endif

namespace magican::menus {

bool ActionsEnabled(RouteReadiness readiness) {
  return readiness == RouteReadiness::kReady;
}

RouteReadiness ClassifyRouteReply(bool reached, int http_status) {
  if (!reached) {
    return RouteReadiness::kStopped;
  }
  if (http_status == 200) {
    return RouteReadiness::kReady;
  }
  if (http_status == 401 || http_status == 403) {
    return RouteReadiness::kExpired;
  }
  return RouteReadiness::kStopped;
}

namespace {

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
constexpr base::TimeDelta kRouteBudget = base::Milliseconds(1500);

void Wipe(std::string& value) {
  std::ranges::fill(value, '\0');
}

std::optional<credential::ApiOrigin> SelectedOrigin() {
  const base::FilePath path = settings::ConfigPathForHome(
      base::GetHomeDir(), settings::CurrentOsName());
  if (path.empty()) {
    return std::nullopt;
  }
  auto document = settings::ReadConfigFile(path);
  if (!document.has_value()) {
    return std::nullopt;
  }
  const std::optional<settings::VoiceSettings> voice =
      settings::ReadVoiceSettings(*document);
  Wipe(*document);
  if (!voice || voice->engine_origin.empty()) {
    return std::nullopt;
  }
  return credential::ParseApiOrigin(voice->engine_origin);
}

// No prompt. The secret and every copy except the returned token are wiped.
std::optional<std::string> ReadToken(const credential::ApiOrigin& origin) {
  const std::string account = credential::EngineKeychainAccount(origin);
  if (!credential::IsKeychainAccount(account)) {
    return std::nullopt;
  }
  auto item = credential::CopyStoredSecret(credential::kEngineSessionService,
                                           account,
                                           /*allow_ui=*/false);
  if (!item.has_value() || !item->has_value()) {
    return std::nullopt;
  }
  std::string secret = std::move(**item);
  auto decoded = credential::DecodeEngineSession(origin, secret);
  Wipe(secret);
  if (!decoded.has_value() || !decoded->has_value() ||
      decoded->value().empty()) {
    if (decoded.has_value() && decoded->has_value()) {
      Wipe(decoded->value());
    }
    return std::nullopt;
  }
  return std::move(decoded->value());
}

RouteReadiness Probe(const credential::ApiOrigin& origin, std::string token) {
  const std::string url = credential::CanonicalEngineOrigin(origin) +
                          "/api/magician/v2/auth/session";
  if (!credential::IsTrustedApiUrl(url, origin)) {
    Wipe(token);
    return RouteReadiness::kStopped;
  }
  std::unique_ptr<credential::FetchTransport> transport;
#if BUILDFLAG(IS_MAC)
  if (origin.scheme == "http") {
    transport =
        credential::CreateDirectLoopbackUrlSessionTransportForBudget(kRouteBudget);
  } else {
    transport = credential::CreateUrlSessionTransportForBudget(kRouteBudget);
  }
#elif BUILDFLAG(IS_LINUX)
  transport = credential::CreateUrlLoaderFetchTransport(kRouteBudget);
#endif
  if (!transport) {
    Wipe(token);
    return RouteReadiness::kStopped;
  }
  credential::OutboundHttp request;
  request.method = "GET";
  request.url = url;
  request.headers.emplace_back("authorization", "Bearer " + token);
  Wipe(token);
  auto response = transport->Send(request);
  for (auto& header : request.headers) {
    Wipe(header.second);
  }
  if (!response.has_value()) {
    return RouteReadiness::kStopped;
  }
  Wipe(response->body);
  for (auto& header : response->headers) {
    Wipe(header.second);
  }
  return ClassifyRouteReply(/*reached=*/true, response->status);
}
#endif

}  // namespace

bool CurrentEngineActionsEnabled() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  const std::optional<credential::ApiOrigin> origin = SelectedOrigin();
  if (!origin) {
    return ActionsEnabled(RouteReadiness::kStopped);
  }
  std::optional<std::string> token = ReadToken(*origin);
  if (!token || token->empty()) {
    if (token) {
      Wipe(*token);
    }
    return ActionsEnabled(RouteReadiness::kExpired);
  }
  return ActionsEnabled(Probe(*origin, std::move(*token)));
#else
  return false;
#endif
}

std::optional<std::string> ReadPresentedEngineSession() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  const std::optional<credential::ApiOrigin> origin = SelectedOrigin();
  if (!origin) {
    return std::nullopt;
  }
  return ReadToken(*origin);
#else
  return std::nullopt;
#endif
}

}  // namespace magican::menus
