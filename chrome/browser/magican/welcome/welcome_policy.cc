// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_policy.h"

#include "base/command_line.h"
#include "chrome/common/chrome_switches.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::welcome {
namespace {

constexpr char kWelcomeDisplayState[] = "magican.welcome.display_state";
constexpr char kNewDesktopLite[] = "magican.welcome.new_desktop_lite";
constexpr char kWelcomeImportRelaunchPending[] =
    "magican.welcome.import_relaunch_pending";

enum class DisplayState { kUnscheduled = 0, kPending = 1, kShown = 2 };

int Stored(DisplayState state) {
  return static_cast<int>(state);
}

}  // namespace

void RegisterWelcomePrefs(PrefRegistrySimple& registry) {
  registry.RegisterIntegerPref(kWelcomeDisplayState,
                               Stored(DisplayState::kUnscheduled));
  registry.RegisterBooleanPref(kNewDesktopLite, false);
  registry.RegisterBooleanPref(kWelcomeImportRelaunchPending, false);
}

bool ConsumeNewDesktopLite(PrefService& prefs) {
  if (!prefs.GetBoolean(kNewDesktopLite)) {
    return false;
  }
  prefs.SetBoolean(kNewDesktopLite, false);
  prefs.CommitPendingWrite();
  return true;
}

bool HasPendingWelcomeImportRelaunch(const PrefService& prefs) {
  return prefs.GetBoolean(kWelcomeImportRelaunchPending);
}

void SetPendingWelcomeImportRelaunch(PrefService& prefs, bool pending) {
  if (HasPendingWelcomeImportRelaunch(prefs) == pending) {
    return;
  }
  prefs.SetBoolean(kWelcomeImportRelaunchPending, pending);
  prefs.CommitPendingWrite();
}

bool AllowsWelcomeOnStartup(const base::CommandLine& command_line) {
  return !command_line.HasSwitch(switches::kNoFirstRun) &&
         !command_line.HasSwitch(switches::kKioskMode) &&
         !command_line.HasSwitch(switches::kApp) &&
         !command_line.HasSwitch(switches::kAppId);
}

void FirstRunWelcomePolicy::Prepare(PrefService& prefs,
                                    const base::CommandLine& command_line,
                                    bool is_first_run) {
  if (is_first_run && !command_line.HasSwitch(switches::kNoFirstRun) &&
      prefs.GetInteger(kWelcomeDisplayState) ==
          Stored(DisplayState::kUnscheduled)) {
    prefs.SetInteger(kWelcomeDisplayState, Stored(DisplayState::kPending));
    prefs.SetBoolean(kNewDesktopLite, true);
    prefs.CommitPendingWrite();
  }
}

bool FirstRunWelcomePolicy::HandlesFirstRun(
    const PrefService& prefs,
    const base::CommandLine& command_line) const {
  return AllowsWelcomeOnStartup(command_line) &&
         (prefs.GetInteger(kWelcomeDisplayState) !=
              Stored(DisplayState::kUnscheduled) ||
          command_line.HasSwitch(switches::kForceFirstRun));
}

bool FirstRunWelcomePolicy::ShouldShow(
    const PrefService& prefs,
    const base::CommandLine& command_line) const {
  return AllowsWelcomeOnStartup(command_line) &&
         (prefs.GetInteger(kWelcomeDisplayState) ==
              Stored(DisplayState::kPending) ||
          (!forced_display_shown_ &&
           command_line.HasSwitch(switches::kForceFirstRun)));
}

void FirstRunWelcomePolicy::MarkShown(PrefService& prefs,
                                      const base::CommandLine& command_line) {
  const bool forced = command_line.HasSwitch(switches::kForceFirstRun);
  forced_display_shown_ |= forced;
  const int state = prefs.GetInteger(kWelcomeDisplayState);
  if (state == Stored(DisplayState::kPending) ||
      (forced && state == Stored(DisplayState::kUnscheduled))) {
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
