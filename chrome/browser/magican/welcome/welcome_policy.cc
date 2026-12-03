// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_policy.h"

#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::welcome {
namespace {

constexpr char kWelcomeDisplayState[] = "magican.welcome.display_state";

enum class DisplayState { kUnscheduled = 0, kPending = 1, kShown = 2 };

int Stored(DisplayState state) {
  return static_cast<int>(state);
}

}  // namespace

void RegisterWelcomePrefs(PrefRegistrySimple& registry) {
  registry.RegisterIntegerPref(kWelcomeDisplayState,
                               Stored(DisplayState::kUnscheduled));
}

void QueueFirstRunWelcome(PrefService& prefs) {
  if (prefs.GetInteger(kWelcomeDisplayState) ==
      Stored(DisplayState::kUnscheduled)) {
    prefs.SetInteger(kWelcomeDisplayState, Stored(DisplayState::kPending));
    prefs.CommitPendingWrite();
  }
}

bool HasPendingWelcome(const PrefService& prefs) {
  return prefs.GetInteger(kWelcomeDisplayState) ==
         Stored(DisplayState::kPending);
}

void MarkWelcomeShown(PrefService& prefs) {
  if (HasPendingWelcome(prefs)) {
    prefs.SetInteger(kWelcomeDisplayState, Stored(DisplayState::kShown));
    prefs.CommitPendingWrite();
  }
}

bool IsIsolatedWelcomePreviewUrl(const GURL& preview, const GURL& live_ui) {
  return preview.is_valid() && preview.SchemeIsHTTPOrHTTPS() &&
         !preview.has_username() && !preview.has_password() &&
         (preview.host() == "localhost" || preview.host() == "127.0.0.1" ||
          preview.HostNoBracketsPiece() == "::1") &&
         !url::Origin::Create(live_ui).IsSameOriginWith(preview);
}

}  // namespace magican::welcome
