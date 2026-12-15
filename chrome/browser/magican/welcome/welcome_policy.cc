// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/welcome/welcome_policy.h"

#include <optional>
#include <string>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/base_paths.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/path_service.h"
#include "base/strings/string_split.h"
#include "base/version.h"
#include "chrome/browser/magican/import/import_constants.h"
#include "chrome/browser/magican/setup/setup_constants.h"
#include "chrome/common/chrome_switches.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace magican::welcome {
namespace {

constexpr char kBrandVersion[] = "magican.welcome.brand_version";
constexpr char kBrandPendingVersion[] = "magican.welcome.brand_pending_version";
constexpr char kBrandBuild[] = "magican.welcome.brand_build";
constexpr char kBrandPendingBuild[] = "magican.welcome.brand_pending_build";
constexpr char kLastInstalledVersion[] = "magican.welcome.last_installed_version";
constexpr char kLastInstalledBuild[] = "magican.welcome.last_installed_build";
constexpr char kPreviousInstalledVersion[] =
    "magican.welcome.previous_installed_version";
constexpr char kPreviousInstalledBuild[] =
    "magican.welcome.previous_installed_build";
constexpr char kInstallerEventPreviousVersion[] =
    "magican.welcome.installer_event_previous_version";
constexpr char kInstallerEventPreviousBuild[] =
    "magican.welcome.installer_event_previous_build";
constexpr char kInstallerEventCurrentVersion[] =
    "magican.welcome.installer_event_current_version";
constexpr char kInstallerEventCurrentBuild[] =
    "magican.welcome.installer_event_current_build";
constexpr char kWelcomeDisplayState[] = "magican.welcome.display_state";
constexpr char kNewDesktopLite[] = "magican.welcome.new_desktop_lite";
constexpr char kWelcomeImportRelaunchPending[] =
    "magican.welcome.import_relaunch_pending";

enum class DisplayState { kUnscheduled = 0, kPending = 1, kShown = 2 };

int Stored(DisplayState state) {
  return static_cast<int>(state);
}

struct InstallerEvent {
  base::FilePath path;
  std::string previous_version;
  std::string previous_build;
  std::string current_version;
  std::string current_build;
};

std::optional<InstallerEvent> ReadInstallerEvent() {
  base::FilePath executable;
  if (!base::PathService::Get(base::FILE_EXE, &executable)) {
    return std::nullopt;
  }
  const base::FilePath bundle = base::apple::GetAppBundlePath(executable);
  if (bundle.empty()) {
    return std::nullopt;
  }
  InstallerEvent event;
  event.path = bundle.AddExtension(FILE_PATH_LITERAL("magican-install-event"));
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(event.path, &contents, 1024)) {
    return std::nullopt;
  }
  const std::vector<std::string> fields = base::SplitString(
      contents, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
  if (fields.size() != 4 || !base::Version(fields[0]).IsValid() ||
      !base::Version(fields[1]).IsValid() ||
      !base::Version(fields[2]).IsValid() ||
      !base::Version(fields[3]).IsValid()) {
    return std::nullopt;
  }
  event.previous_version = fields[0];
  event.previous_build = fields[1];
  event.current_version = fields[2];
  event.current_build = fields[3];
  return event;
}

}  // namespace

void RegisterWelcomePrefs(PrefRegistrySimple& registry) {
  registry.RegisterStringPref(kBrandVersion, "");
  registry.RegisterStringPref(kBrandPendingVersion, "");
  registry.RegisterStringPref(kBrandBuild, "");
  registry.RegisterStringPref(kBrandPendingBuild, "");
  registry.RegisterIntegerPref(kWelcomeDisplayState,
                               Stored(DisplayState::kUnscheduled));
  registry.RegisterBooleanPref(kNewDesktopLite, false);
  registry.RegisterBooleanPref(kWelcomeImportRelaunchPending, false);
}

void RegisterWelcomeLocalStatePrefs(PrefRegistrySimple& registry) {
  registry.RegisterStringPref(kLastInstalledVersion, "");
  registry.RegisterStringPref(kLastInstalledBuild, "");
  registry.RegisterStringPref(kPreviousInstalledVersion, "");
  registry.RegisterStringPref(kPreviousInstalledBuild, "");
  registry.RegisterStringPref(kInstallerEventPreviousVersion, "");
  registry.RegisterStringPref(kInstallerEventPreviousBuild, "");
  registry.RegisterStringPref(kInstallerEventCurrentVersion, "");
  registry.RegisterStringPref(kInstallerEventCurrentBuild, "");
}

void PrepareBrandUpdate(PrefService& prefs,
                        std::string_view version,
                        std::string_view build_id) {
  const base::Version current{std::string(version)};
  if (!current.IsValid()) return;
  const base::Version previous(prefs.GetString(kBrandVersion));
  if (!previous.IsValid()) {
    prefs.SetString(kBrandVersion, std::string(version));
    if (!build_id.empty()) {
      prefs.SetString(kBrandBuild, std::string(build_id));
    } else {
      prefs.ClearPref(kBrandBuild);
    }
    prefs.ClearPref(kBrandPendingVersion);
    prefs.ClearPref(kBrandPendingBuild);
  } else if (current.CompareTo(previous) < 0) {
    // A rollback is not a new reveal and must not acknowledge a future build.
    prefs.SetString(kBrandVersion, std::string(version));
    prefs.ClearPref(kBrandPendingVersion);
    if (!build_id.empty()) {
      prefs.SetString(kBrandBuild, std::string(build_id));
    } else {
      prefs.ClearPref(kBrandBuild);
    }
    prefs.ClearPref(kBrandPendingBuild);
  } else if (current.CompareTo(previous) > 0) {
    // Always bind the pending acknowledgement to the binary running now.
    // A later launch may be a different revision or may have rolled back.
    prefs.SetString(kBrandPendingVersion, std::string(version));
    if (!build_id.empty()) {
      prefs.SetString(kBrandPendingBuild, std::string(build_id));
    } else {
      prefs.ClearPref(kBrandPendingBuild);
    }
  } else {
    // The running product version matches the accepted baseline. An older
    // pending product upgrade has therefore been rolled back.
    if (!prefs.GetString(kBrandPendingVersion).empty()) {
      prefs.ClearPref(kBrandPendingVersion);
      prefs.ClearPref(kBrandPendingBuild);
    }
    if (build_id.empty()) {
      // An unknown running revision cannot acknowledge a prior pending build.
      prefs.ClearPref(kBrandPendingBuild);
    } else {
      const std::string previous_build = prefs.GetString(kBrandBuild);
      // A missing baseline is a migration/first observation, not evidence that
      // an update occurred. Seed it silently; later same-version builds can be
      // admitted and acknowledged like version upgrades.
      if (previous_build.empty()) {
        prefs.SetString(kBrandBuild, std::string(build_id));
        prefs.ClearPref(kBrandPendingBuild);
      } else if (previous_build == build_id) {
        // A return to the accepted binary cancels an unacknowledged revision.
        prefs.ClearPref(kBrandPendingBuild);
      } else {
        // Replace any stale pending revision with the exact running revision.
        prefs.SetString(kBrandPendingBuild, std::string(build_id));
      }
    }
  }
  prefs.CommitPendingWrite();
}

void PrepareBrandUpdate(PrefService& prefs,
                        PrefService& local_state,
                        std::string_view version,
                        std::string_view build_id) {
  const base::Version current{std::string(version)};
  if (!current.IsValid()) {
    return;
  }

  if (auto event = ReadInstallerEvent()) {
    const base::Version event_current(event->current_version);
    if (event_current == current) {
      local_state.SetString(kInstallerEventPreviousVersion,
                            event->previous_version);
      local_state.SetString(kInstallerEventPreviousBuild,
                            event->previous_build);
      local_state.SetString(kInstallerEventCurrentVersion,
                            event->current_version);
      local_state.SetString(kInstallerEventCurrentBuild,
                            event->current_build);
      local_state.CommitPendingWrite();
      base::DeleteFile(event->path);
    }
  }
  const base::Version installer_previous(
      local_state.GetString(kInstallerEventPreviousVersion));
  const base::Version installer_current(
      local_state.GetString(kInstallerEventCurrentVersion));
  const bool installer_update =
      installer_previous.IsValid() && installer_current.IsValid() &&
      installer_current == current &&
      installer_current.CompareTo(installer_previous) >= 0 &&
      (installer_current.CompareTo(installer_previous) != 0 ||
       local_state.GetString(kInstallerEventPreviousBuild) !=
           local_state.GetString(kInstallerEventCurrentBuild));

  std::string previous_version = local_state.GetString(kLastInstalledVersion);
  std::string previous_build = local_state.GetString(kLastInstalledBuild);
  const base::Version last_installed(previous_version);
  const std::string last_build = previous_build;
  const int version_comparison = last_installed.IsValid()
                                     ? current.CompareTo(last_installed)
                                     : 0;
  const bool version_changed = last_installed.IsValid() &&
                               version_comparison != 0;
  const bool version_advanced = version_comparison > 0;
  const bool build_changed = !build_id.empty() && !last_build.empty() &&
                             build_id != last_build;
  const bool known_install_change =
      version_advanced || (!version_changed && build_changed);

  if (!last_installed.IsValid()) {
    // A fresh Local State has no evidence of an earlier installed build.
    // Record the running build as the baseline without creating a reveal.
    local_state.SetString(kLastInstalledVersion, std::string(version));
    if (!build_id.empty()) {
      local_state.SetString(kLastInstalledBuild, std::string(build_id));
    }
  } else if (known_install_change) {
    // Retain the immediately preceding install identity so profiles created
    // after this launch can still distinguish an update from first install.
    local_state.SetString(kPreviousInstalledVersion, previous_version);
    if (!last_build.empty()) {
      local_state.SetString(kPreviousInstalledBuild, last_build);
    } else {
      local_state.ClearPref(kPreviousInstalledBuild);
    }
    local_state.SetString(kLastInstalledVersion, std::string(version));
    if (!build_id.empty()) {
      local_state.SetString(kLastInstalledBuild, std::string(build_id));
    } else if (version_changed) {
      local_state.ClearPref(kLastInstalledBuild);
    }
  } else if (version_changed) {
    // A rollback updates the installed identity but is not evidence of a new
    // reveal. Drop a stale retained transition so it cannot be replayed by a
    // profile created after the rollback.
    local_state.SetString(kLastInstalledVersion, std::string(version));
    if (!build_id.empty()) {
      local_state.SetString(kLastInstalledBuild, std::string(build_id));
    } else {
      local_state.ClearPref(kLastInstalledBuild);
    }
    local_state.ClearPref(kPreviousInstalledVersion);
    local_state.ClearPref(kPreviousInstalledBuild);
  } else if (!build_id.empty() && last_build.empty()) {
    // Learn a build id only when the product version itself stayed fixed;
    // an unknown id cannot prove that an update occurred.
    local_state.SetString(kLastInstalledBuild, std::string(build_id));
  }
  local_state.CommitPendingWrite();

  const std::string profile_version = prefs.GetString(kBrandVersion);
  if (base::Version(profile_version).IsValid()) {
    PrepareBrandUpdate(prefs, version, build_id);
    return;
  }

  const base::Version prior_recorded(
      local_state.GetString(kPreviousInstalledVersion));
  const std::string prior_build =
      local_state.GetString(kPreviousInstalledBuild);
  const std::string current_local_version =
      local_state.GetString(kLastInstalledVersion);
  const std::string current_local_build =
      local_state.GetString(kLastInstalledBuild);
  const bool retained_change = prior_recorded.IsValid() &&
      (prior_recorded.CompareTo(base::Version(current_local_version)) != 0 ||
       (!prior_build.empty() && !current_local_build.empty() &&
        prior_build != current_local_build));
  if (retained_change || installer_update) {
    prefs.SetString(kBrandPendingVersion, std::string(version));
    if (!build_id.empty()) {
      prefs.SetString(kBrandPendingBuild, std::string(build_id));
    } else {
      prefs.ClearPref(kBrandPendingBuild);
    }
    prefs.CommitPendingWrite();
    return;
  }
  PrepareBrandUpdate(prefs, version, build_id);
}

bool HasPendingBrandUpdate(const PrefService& prefs) {
  return !prefs.GetString(kBrandPendingVersion).empty() ||
         !prefs.GetString(kBrandPendingBuild).empty();
}

bool ClaimBrandLaunchReveal() {
  // WebUI message handlers run on the UI sequence. Keep this process-local:
  // every app launch gets one claim, while multiple profiles/windows in the
  // same launch cannot replay the reveal.
  static bool claimed = false;
  if (claimed) {
    return false;
  }
  claimed = true;
  return true;
}

void CompleteBrandUpdate(PrefService& prefs) {
  const std::string pending = prefs.GetString(kBrandPendingVersion);
  const std::string pending_build = prefs.GetString(kBrandPendingBuild);
  if (pending.empty() && pending_build.empty()) return;
  if (!pending.empty()) {
    prefs.SetString(kBrandVersion, pending);
    if (pending_build.empty()) {
      // The new product version was shown while its build ID was unavailable;
      // don't carry the prior version's build baseline into it.
      prefs.ClearPref(kBrandBuild);
    }
  }
  if (!pending_build.empty()) prefs.SetString(kBrandBuild, pending_build);
  prefs.ClearPref(kBrandPendingVersion);
  prefs.ClearPref(kBrandPendingBuild);
  prefs.CommitPendingWrite();
}

std::optional<GURL> PendingFirstDaysFeed(const PrefService& prefs) {
  if (!prefs.GetBoolean(kNewDesktopLite)) {
    return std::nullopt;
  }
  return GURL("magican://feed?new-desktop=1#import-browser");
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

std::optional<WelcomeBrowserLink> AdmittedWelcomeBrowserLink(
    const GURL& target,
    const GURL& harness_settings) {
  if (!target.is_valid()) {
    return std::nullopt;
  }
  // Exact new-tab URLs close Welcome. Browse may carry a local return hint
  // and Finish may carry the import offer. Reject other queries and refs.
  if (target == GURL("chrome://newtab/") ||
      target == GURL("chrome://newtab/#setup-running") ||
      target == GURL("chrome://newtab/#import-browser")) {
    return WelcomeBrowserLink{target, true};
  }
  // An invalid settings URL compares equal to every invalid GURL. Require a
  // real destination before either harness form is admitted.
  if (harness_settings.is_valid() &&
      (target == GURL("magican://settings#harness-auth") ||
       target == harness_settings)) {
    return WelcomeBrowserLink{harness_settings, false};
  }
  const GURL import_from_welcome = browser_import::ImportFromWelcomeUrl();
  if (target == GURL("magican://import/#from-welcome") ||
      target == import_from_welcome ||
      target == GURL(browser_import::kImportUrl) ||
      target == GURL("magican://import") ||
      target == GURL("magican://import/")) {
    return WelcomeBrowserLink{import_from_welcome, false};
  }
  // Exact checklist page. A different path, query, or ref is rejected, as are
  // the Run and Connect setup hosts.
  if (target == GURL(magican::setup::kSetupUrl)) {
    return WelcomeBrowserLink{GURL(magican::setup::kSetupUrl), false};
  }
  return std::nullopt;
}

bool IsIsolatedWelcomePreviewUrl(const GURL& preview, const GURL& live_ui) {
  return preview.is_valid() && preview.SchemeIsHTTPOrHTTPS() &&
         !preview.has_username() && !preview.has_password() &&
         (preview.host() == "localhost" || preview.host() == "127.0.0.1" ||
          preview.HostNoBracketsPiece() == "::1") &&
         !url::Origin::Create(live_ui).IsSameOriginWith(preview);
}

}  // namespace magican::welcome
