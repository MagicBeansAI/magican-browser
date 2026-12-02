// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_runner.h"

#include <unistd.h>

#include <algorithm>
#include <utility>

#include "base/containers/contains.h"
#include "base/files/scoped_file.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/threading/platform_thread.h"
#include "chrome/browser/magican/desktop_retire/retire_files.h"
#include "chrome/browser/magican/runtime/launch_agent_mac.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/uninstall_plan.h"

namespace magican::desktop_retire {
namespace {

constexpr size_t kPlistLimit = 1024 * 1024;
constexpr size_t kMarkerLimit = 64;
constexpr char kDesktopBundleName[] = "Magican.app";

// How long a booted-out backend may take to leave launchd before it is
// bootstrapped again.
constexpr int kBootoutPolls = 50;
constexpr base::TimeDelta kBootoutPoll = base::Milliseconds(100);

bool NamesBrowser(const std::optional<std::string>& contents) {
  return contents.has_value() &&
         base::TrimWhitespaceASCII(*contents, base::TRIM_ALL) == "browser";
}

void AddUnique(std::vector<base::FilePath>& paths, base::FilePath path) {
  path = path.StripTrailingSeparators();
  if (!path.empty() && !base::Contains(paths, path)) {
    paths.push_back(std::move(path));
  }
}

bool IsDesktopIdentifier(const std::optional<std::string>& identifier) {
  return identifier == kDesktopBundleId;
}

// Unloads the agent at `plist`, while its contents still satisfy `matches`,
// and moves the file under backup/. True when nothing is left to do.
template <typename Matches>
bool UnloadAndBackUp(const base::FilePath& plist,
                     Matches matches,
                     const RetirePaths& paths,
                     RetireOs& os,
                     std::optional<MovedPlist>* moved) {
  const std::optional<std::string> contents =
      ReadSmallRegularFile(plist, kPlistLimit);
  if (!contents || !matches(*contents)) {
    return true;
  }
  // Fails harmlessly when the agent is not loaded.
  os.Launchctl().Run({"bootout", runtime::GuiDomain(os.Uid()), plist.value()});
  std::optional<base::FilePath> backup =
      MoveToBackup(plist, BackupDirectory(paths.support));
  if (!backup) {
    return false;
  }
  *moved = MovedPlist{plist, std::move(*backup)};
  return true;
}

// Reloads the backend LaunchAgent so it reads its rewritten arguments, only
// when it is loaded now: a service the user stopped stays stopped and reads
// the file at its next load. Under the runtime-lifecycle lease, so no other
// browser's runtime mutation interleaves.
void ReloadBackend(const RetirePaths& paths, RetireOs& os, RunResult& result) {
  base::ScopedFD lease;
  if (runtime::TakeRuntimeLifecycleLease(paths.support, &lease) ==
      runtime::RunLockResult::kHeldElsewhere) {
    result.failures.push_back(
        "Magican's background service is busy, so it picks up the change at "
        "your next login.");
    return;
  }
  const uid_t uid = os.Uid();
  runtime::LaunchctlRunner& launchctl = os.Launchctl();
  if (!launchctl.Run({"print", runtime::ServiceTarget(uid)}).success) {
    return;
  }
  launchctl.Run(runtime::BootoutArgs(uid));
  for (int i = 0; i < kBootoutPolls &&
                  launchctl.Run({"print", runtime::ServiceTarget(uid)}).success;
       ++i) {
    base::PlatformThread::Sleep(kBootoutPoll);
  }
  if (!runtime::EnsureServiceStarted(launchctl, uid, paths.backend_plist)
           .has_value()) {
    result.failures.push_back(
        "Magican's background service didn't start again. Start it from "
        "Magican's Settings, This Mac.");
  }
}

void SetPrior(RetireRecord& record, MarkerPrior prior) {
  auto existing =
      std::ranges::find(record.markers, prior.marker, &MarkerPrior::marker);
  if (existing != record.markers.end()) {
    *existing = std::move(prior);
  } else {
    record.markers.push_back(std::move(prior));
  }
}

}  // namespace

RetirePaths::RetirePaths() = default;
RetirePaths::RetirePaths(const RetirePaths&) = default;
RetirePaths& RetirePaths::operator=(const RetirePaths&) = default;
RetirePaths::~RetirePaths() = default;

BundleProbe::BundleProbe() = default;
BundleProbe::BundleProbe(const BundleProbe&) = default;
BundleProbe& BundleProbe::operator=(const BundleProbe&) = default;
BundleProbe::~BundleProbe() = default;

RunResult::RunResult() = default;
RunResult::RunResult(const RunResult&) = default;
RunResult& RunResult::operator=(const RunResult&) = default;
RunResult::~RunResult() = default;

RetirePaths RetirePathsFor(
    const base::FilePath& home,
    const base::FilePath& runtime_root,
    const base::FilePath& own_bundle,
    const std::optional<std::string>& quit_marker_override) {
  RetirePaths paths;
  if (home.empty() || !home.IsAbsolute()) {
    return paths;
  }
  paths.home = home;
  paths.support = runtime::SupportDirectory(home);
  if (runtime_root.IsAbsolute()) {
    paths.runtime_root = runtime_root;
  }
  paths.app_data = DesktopAppDataDirectory(home);
  paths.own_bundle = own_bundle;
  paths.quit_marker =
      runtime::DesktopQuitMarkerPath(quit_marker_override, paths.support);
  paths.backend_plist = runtime::LaunchAgentPlistPath(home);
  paths.login_item_plist = LoginItemPlistPath(home);
  paths.legacy_agent_plist = LegacyAgentPlistPath(home);
  return paths;
}

Footprint CollectFootprint(const BundleProbe& probe,
                           const RetirePaths& paths,
                           RetireOs& os) {
  Footprint footprint;
  if (paths.home.empty()) {
    return footprint;
  }
  footprint.record = ReadRecord(paths.support);
  footprint.running = probe.running || os.DesktopRunning();

  std::vector<base::FilePath> candidates;
  for (const base::FilePath& path : probe.registered) {
    AddUnique(candidates, path);
  }
  for (const base::FilePath& path : probe.running_bundles) {
    AddUnique(candidates, path);
  }
  AddUnique(candidates,
            base::FilePath("/Applications").AppendASCII(kDesktopBundleName));
  AddUnique(
      candidates,
      paths.home.AppendASCII("Applications").AppendASCII(kDesktopBundleName));

  if (std::optional<std::string> login =
          ReadSmallRegularFile(paths.login_item_plist, kPlistLimit);
      login && IsDesktopLoginItem(*login)) {
    const std::vector<std::string> args = PlistProgramArguments(*login);
    if (auto bundle = BundleOfExecutable(base::FilePath(args.front()))) {
      AddUnique(candidates, *bundle);
    }
    footprint.login_item_plist = std::move(login);
  }
  footprint.legacy_agent_present =
      ReadSmallRegularFile(paths.legacy_agent_plist, kPlistLimit).has_value();
  footprint.backend_plist =
      ReadSmallRegularFile(paths.backend_plist, kPlistLimit);
  if (footprint.backend_plist) {
    if (auto bundle = SupervisedDesktopBundle(*footprint.backend_plist)) {
      footprint.supervised_bundle_is_desktop =
          IsDesktopIdentifier(os.BundleIdentifier(*bundle));
      AddUnique(candidates, *bundle);
    }
  }

  for (const base::FilePath& candidate : candidates) {
    if (!candidate.IsAbsolute() || candidate == paths.own_bundle ||
        (!paths.own_bundle.empty() && paths.own_bundle.IsParent(candidate)) ||
        IsIgnoredLocation(candidate, paths.home) ||
        !IsDesktopIdentifier(os.BundleIdentifier(candidate))) {
      continue;
    }
    footprint.bundles.push_back(
        {candidate, IsRemovableLocation(candidate, paths.home)});
  }

  for (OwnerMarker marker : kAllOwnerMarkers) {
    footprint.markers.push_back(ReadOwnerMarker(
        marker, paths.support, paths.runtime_root, paths.app_data));
  }
  return footprint;
}

base::FilePath SupervisorQuitMarkerPath(const Footprint& footprint,
                                        const RetirePaths& paths) {
  if (footprint.backend_plist) {
    if (auto marker = SupervisorQuitMarker(*footprint.backend_plist)) {
      return *marker;
    }
  }
  return paths.quit_marker;
}

bool WriteRelaunchGuard(const Footprint& footprint, const RetirePaths& paths) {
  if (!RelaunchGuardNeeded(footprint)) {
    return true;
  }
  return WriteQuitMarker(SupervisorQuitMarkerPath(footprint, paths),
                         base::StrCat({"quit-from=magican-retire-guard pid=",
                                       base::NumberToString(getpid()), "\n"}));
}

RunResult RunRetirement(const RetirePlan& plan,
                        const Footprint& footprint,
                        const RetirePaths& paths,
                        RetireOs& os,
                        base::Time now) {
  RunResult result;
  if (plan.empty() || paths.home.empty()) {
    return result;
  }
  RetireRecord record = footprint.record.value_or(RetireRecord());
  const auto save = [&paths, &record] { WriteRecord(paths.support, record); };

  if (plan.needs_consent) {
    record.asked_at = now;
    // Live, whatever the plan saw: Desktop may have started since.
    const bool running = os.DesktopRunning();
    if (plan.Has(Step::kWriteQuitMarker) || running) {
      WriteQuitMarker(SupervisorQuitMarkerPath(footprint, paths),
                      base::StrCat({"quit-from=magican-retire pid=",
                                    base::NumberToString(getpid()), "\n"}));
    }
    if (running && !os.QuitDesktop()) {
      result.aborted = true;
      result.failures.push_back(
          "The old Magican app didn't quit, so nothing was changed. Quit it "
          "from its menu-bar icon, then open Magican again.");
      record.state = RetireState::kPending;
      save();
      return result;
    }
  }

  if (plan.Has(Step::kUnloadLoginItem) &&
      !UnloadAndBackUp(
          paths.login_item_plist,
          [](std::string_view contents) {
            return IsDesktopLoginItem(contents);
          },
          paths, os, &record.login_item)) {
    result.failures.push_back(
        base::StrCat({"Couldn't remove the old app's login item at ",
                      paths.login_item_plist.value(), "."}));
  }
  if (plan.Has(Step::kRemoveLegacyAgent) &&
      !UnloadAndBackUp(
          paths.legacy_agent_plist, [](std::string_view) { return true; },
          paths, os, &record.legacy_agent)) {
    result.failures.push_back(
        base::StrCat({"Couldn't remove the old app's launch agent at ",
                      paths.legacy_agent_plist.value(), "."}));
  }
  save();

  if (plan.Has(Step::kStopSupervisingDesktop)) {
    const std::optional<std::string> contents =
        ReadSmallRegularFile(paths.backend_plist, kPlistLimit);
    const std::optional<std::string> rewritten =
        contents ? WithoutDesktopSupervision(*contents) : std::nullopt;
    if (rewritten) {
      std::optional<base::FilePath> backup =
          CopyToBackup(paths.backend_plist, BackupDirectory(paths.support));
      if (!backup ||
          !AtomicReplaceFile(paths.backend_plist, *rewritten, 0644)) {
        result.failures.push_back(
            "Couldn't update Magican's background service, so it may still "
            "reopen the old app.");
      } else {
        record.backend_plist = MovedPlist{paths.backend_plist, *backup};
        save();
        ReloadBackend(paths, os, result);
      }
    }
  }

  for (const base::FilePath& bundle : plan.bundles_to_trash) {
    // Replaced (a DMG drag) or removed since the plan: not Desktop any more.
    if (!IsDesktopIdentifier(os.BundleIdentifier(bundle))) {
      continue;
    }
    if (std::optional<base::FilePath> trashed = os.MoveToTrash(bundle)) {
      record.trashed.push_back({bundle, std::move(*trashed)});
    } else {
      result.failures.push_back(
          base::StrCat({"Couldn't move ", bundle.value(),
                        " to the Trash. Drag it there from Applications."}));
      AddUnique(record.left_in_place, bundle);
    }
    save();
  }
  for (const base::FilePath& bundle : plan.bundles_left_in_place) {
    AddUnique(record.left_in_place, bundle);
  }

  bool ownership_moved = false;
  for (OwnerMarker marker : plan.markers_to_write) {
    const base::FilePath path = OwnerMarkerPath(
        marker, paths.support, paths.runtime_root, paths.app_data);
    // Re-read: the plan's view may be old.
    std::optional<std::string> contents =
        ReadSmallRegularFile(path, kMarkerLimit);
    if (path.empty() || NamesBrowser(contents)) {
      continue;
    }
    // The prior state is on disk before the marker changes.
    SetPrior(record, MarkerPrior{marker, path, std::move(contents)});
    save();
    if (!WriteOwnerMarker(marker, kBrowserMarkerContents, paths.support,
                          paths.runtime_root, paths.app_data)) {
      if (plan.needs_consent) {
        result.failures.push_back(
            base::StrCat({"Couldn't hand ", OwnerMarkerName(marker),
                          " over to Magican at ", path.value(), "."}));
      }
      continue;
    }
    ownership_moved |= marker == OwnerMarker::kHostGateway ||
                       marker == OwnerMarker::kEdgeClient;
  }

  if (plan.Has(Step::kRegisterLoginItem) && !record.registered_login_item) {
    if (os.RegisterLoginItem()) {
      record.registered_login_item = true;
    } else {
      result.failures.push_back(
          "Magican couldn't add itself as a login item. Turn on Magican in "
          "System Settings, General, Login Items.");
    }
  }

  result.restart_browser = plan.Has(Step::kRestartBrowser) && ownership_moved;
  // A silent run (no Desktop left) after a rollback keeps that state, so a
  // reinstalled Desktop is still never asked about.
  if (plan.needs_consent || !footprint.record ||
      record.state != RetireState::kRolledBack) {
    record.state = RetireState::kDone;
  }
  save();
  return result;
}

bool RecordDeclined(const std::optional<RetireRecord>& record,
                    const RetirePaths& paths,
                    base::Time now) {
  RetireRecord declined = record.value_or(RetireRecord());
  declined.state = RetireState::kDeclined;
  declined.asked_at = now;
  return WriteRecord(paths.support, declined);
}

RunResult RunRollback(const RetirePaths& paths, RetireOs& os) {
  RunResult result;
  std::optional<RetireRecord> record = ReadRecord(paths.support);
  if (!record) {
    return result;
  }
  const uid_t uid = os.Uid();
  for (RollbackStep step : PlanRollback(*record)) {
    switch (step) {
      case RollbackStep::kPutBackBundles:
        for (const TrashedBundle& bundle : record->trashed) {
          if (!os.PutBack(bundle)) {
            result.failures.push_back(base::StrCat(
                {"Couldn't put ", bundle.from.value(),
                 " back from the Trash. Use Put Back in the Trash."}));
          }
        }
        break;
      case RollbackStep::kRestoreLoginItem:
      case RollbackStep::kRestoreLegacyAgent: {
        const MovedPlist& moved = step == RollbackStep::kRestoreLoginItem
                                      ? *record->login_item
                                      : *record->legacy_agent;
        if (RestoreFromBackup(moved, /*overwrite=*/false)) {
          os.Launchctl().Run(runtime::BootstrapArgs(uid, moved.original));
        } else {
          result.failures.push_back(
              base::StrCat({"Couldn't restore ", moved.original.value(), "."}));
        }
        break;
      }
      case RollbackStep::kRestoreBackendPlist: {
        const std::optional<std::string> original =
            ReadSmallRegularFile(record->backend_plist->backup, kPlistLimit);
        const std::optional<base::FilePath> watched =
            original ? SupervisedDesktopBundle(*original) : std::nullopt;
        // Never point the supervisor back at a path that is now the
        // browser (desktop_app.rs would refuse it anyway).
        if (!watched || !IsDesktopIdentifier(os.BundleIdentifier(*watched))) {
          result.failures.push_back(
              "Magican's background service was left as it is: the app it "
              "watched is no longer the old Magican.");
          break;
        }
        if (!RestoreFromBackup(*record->backend_plist, /*overwrite=*/true)) {
          result.failures.push_back(
              "Couldn't restore Magican's background service settings.");
          break;
        }
        ReloadBackend(paths, os, result);
        break;
      }
      case RollbackStep::kRestoreMarkers:
        for (const MarkerPrior& prior : record->markers) {
          if (!RestoreOwnerMarker(prior)) {
            result.failures.push_back(
                base::StrCat({"Couldn't restore ", prior.path.value(), "."}));
          }
        }
        break;
      case RollbackStep::kUnregisterLoginItem:
        os.UnregisterLoginItem();
        record->registered_login_item = false;
        break;
      case RollbackStep::kRestartBrowser:
        result.restart_browser = true;
        break;
    }
  }
  record->state = RetireState::kRolledBack;
  WriteRecord(paths.support, *record);
  return result;
}

}  // namespace magican::desktop_retire
