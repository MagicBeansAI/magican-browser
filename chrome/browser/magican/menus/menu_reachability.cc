// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/menus/menu_reachability.h"

#include <algorithm>
#include <utility>

#include "build/build_config.h"
#include "chrome/browser/magican/menus/host_gateway_client.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "base/files/file_util.h"
#include "chrome/browser/magican/credential/credential_platform.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#endif

namespace magican::menus {

bool ActionsEnabled(bool host_token_parses, bool session_stored) {
  return host_token_parses && session_stored;
}

namespace {

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
void Wipe(std::string& value) {
  std::ranges::fill(value, '\0');
}

// A stored non-empty engine token. http loopback and https both count.
// An empty or null token is a logout. The secret and the decoded token are
// wiped before return.
bool SessionStored() {
  const base::FilePath path = settings::ConfigPathForHome(
      base::GetHomeDir(), settings::CurrentOsName());
  if (path.empty()) {
    return false;
  }
  auto document = settings::ReadConfigFile(path);
  if (!document.has_value()) {
    return false;
  }
  const std::optional<settings::VoiceSettings> voice =
      settings::ReadVoiceSettings(*document);
  Wipe(*document);
  if (!voice || voice->engine_origin.empty()) {
    return false;
  }
  const std::optional<credential::ApiOrigin> origin =
      credential::ParseApiOrigin(voice->engine_origin);
  if (!origin) {
    return false;
  }
  const std::string account = credential::EngineKeychainAccount(*origin);
  if (!credential::IsKeychainAccount(account)) {
    return false;
  }
  auto item = credential::CopyStoredSecret(credential::kEngineSessionService,
                                           account,
                                           /*allow_ui=*/false);
  if (!item.has_value() || !item->has_value()) {
    return false;
  }
  std::string secret = std::move(**item);
  auto decoded = credential::DecodeEngineSession(*origin, secret);
  Wipe(secret);
  if (!decoded.has_value() || !decoded->has_value() ||
      decoded->value().empty()) {
    if (decoded.has_value() && decoded->has_value()) {
      Wipe(decoded->value());
    }
    return false;
  }
  Wipe(decoded->value());
  return true;
}
#endif

}  // namespace

bool CurrentEngineActionsEnabled() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return ActionsEnabled(HostGatewayTokenParses(), SessionStored());
#else
  return false;
#endif
}

}  // namespace magican::menus
