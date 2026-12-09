// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/edge/selected_engine.h"

#include <utility>

#include "base/synchronization/lock.h"
#include "chrome/browser/magican/credential/credential_policy.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_service.h"
#include "chrome/browser/magican/settings/settings_store.h"

namespace magican::edge {

std::optional<GURL> ReadSelectedSettingsEngine() {
  const auto path = settings::SettingsConfigPath();
  if (!path.IsAbsolute()) {
    return std::nullopt;
  }
  const auto document = settings::ReadConfigFile(path);
  if (!document) {
    return std::nullopt;
  }
  const auto configured = settings::ReadSettingsEngineUrl(*document);
  if (!configured) {
    return std::nullopt;
  }
  GURL url(*configured);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() ||
      url.has_password() || url.has_query() || url.has_ref() ||
      url.path() != "/" || !credential::ParseApiOrigin(url.spec())) {
    return std::nullopt;
  }
  return url;
}

std::optional<SelectedEngineRoute> ReadSelectedSettingsEngineRoute() {
  base::AutoLock lock(settings::SettingsWriteLock());
  auto url = ReadSelectedSettingsEngine();
  if (!url) {
    return std::nullopt;
  }
  return SelectedEngineRoute{std::move(*url), settings::EngineRouteRevision()};
}

}  // namespace magican::edge
