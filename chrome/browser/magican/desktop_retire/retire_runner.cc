// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/desktop_retire/retire_runner.h"

#include <unistd.h>

#include <algorithm>
#include <utility>

#include "base/containers/contains.h"
#include "base/files/file_util.h"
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
// 15 s: the supervisor gives each child up to 10 s to stop
// (magic-supervisor main.rs) before the job leaves launchd (Fable r1 note).
constexpr int kBootoutPolls = 150;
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

constexpr char kRecordFailure[] =
    "Magican couldn't save its record of the change, so nothing more was "
    "changed. Check that there is free disk space, then open Magican again.";

bool PathPresent(const base::FilePath& path) {
  return !path.empty() && base::PathExists(path);
}

// Unloads the agent at `plist` (while its contents still satisfy
// `matches`) and moves it under backup/, writing the move ahead in the
// record first. False with a failure when something could not be done; on
// a record failure `*record_failed` is set and nothing has changed.
template <typename Matches>
bool UnloadAndBackUp(const base::FilePath& plist,
                     Matches matches,
                     const RetirePaths& paths,
                     RetireOs& os,
                     RetireRecord& record,
                     std::optional<MovedPlist> RetireRecord::* field,
                     bool unload_job,
                     bool* record_failed) {
  const std::optional<std::string> contents =
      ReadSmallRegularFile(plist, kPlistLimit);
  if (!contents || !matches(*contents)) {
    return true;
  }
  const std::optional<base::FilePath> backup =
      BackupPathFor(plist, BackupDirectory(paths.support));
  if (!backup) {
    return false;
  }
  // Write ahead: a crash after the move still finds the plist (Fable r1 #4).
  const std::optional<MovedPlist> previous = record.*field;
  record.*field = MovedPlist{plist, *backup};
  if (field == &RetireRecord::login_item) {
    record.login_item_enabled = !PlistDisabled(*contents);
  }
  if (!WriteRecord(paths.support, record)) {
    record.*field = previous;
    *record_failed = true;
    return false;
  }
  // Fails harmlessly when the agent is not loaded. Skipped while an
  // unverified copy runs: booting out the job that started it would end
  // it, and the dialog says it is not changed (Fable r3 note). The moved
  // plist is forgotten by launchd at the next login.
  if (unload_job) {
    os.Launchctl().Run(
        {"bootout", runtime::GuiDomain(os.Uid()), plist.value()});
  }
  if (!MoveFileTo(plist, *backup)) {
    record.*field = previous;
    WriteRecord(paths.support, record);
    return false;
  }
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

  footprint.collected_at = base::Time::Now();
  // Running: verified on the process, never on its bundle path, which after
  // a DMG drag can be the browser's own (Fable r3-1). A verified process is
  // Desktop, also from a translocation, and the consented run quits it.
  // Any other is an unverified copy: the markers wait until it has quit.
  // It is named by path only when that path is still a copy of its own
  // (not the browser's bundle, a Trash or a translocation).
  for (const RunningDesktopApp& app : probe.running) {
    if (os.IsSignedDesktopProcess(app.pid)) {
      footprint.running = true;
      continue;
    }
    footprint.unverified_running = true;
    const base::FilePath& bundle = app.bundle;
    if (!bundle.empty() && bundle.IsAbsolute() && bundle != paths.own_bundle &&
        !(!paths.own_bundle.empty() && paths.own_bundle.IsParent(bundle)) &&
        !IsIgnoredLocation(bundle, paths.home) &&
        IsDesktopIdentifier(os.BundleIdentifier(bundle)) &&
        !os.IsSignedDesktop(bundle)) {
      AddUnique(footprint.unverified_bundles, bundle);
    }
  }
  footprint.running |= os.DesktopRunning();

  std::vector<base::FilePath> candidates;
  for (const base::FilePath& path : probe.registered) {
    AddUnique(candidates, path);
  }
  for (const RunningDesktopApp& app : probe.running) {
    if (!app.bundle.empty()) {
      AddUnique(candidates, app.bundle);
    }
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
    // Not installed copies: a Trash, a translocation, a read-only disk
    // image. Any other location, /Volumes included, counts (Fable r1 #5).
    if (!candidate.IsAbsolute() || candidate == paths.own_bundle ||
        (!paths.own_bundle.empty() && paths.own_bundle.IsParent(candidate)) ||
        IsIgnoredLocation(candidate, paths.home) ||
        !IsDesktopIdentifier(os.BundleIdentifier(candidate)) ||
        OnReadOnlyVolume(candidate)) {
      continue;
    }
    if (!os.IsSignedDesktop(candidate)) {
      AddUnique(footprint.unverified_bundles, candidate);
      continue;
    }
    footprint.bundles.push_back(
        {candidate,
         ResolvedRemovableBundle(candidate, paths.home).has_value()});
  }

  footprint.unverified_present =
      footprint.unverified_running || !footprint.unverified_bundles.empty();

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
  if (plan.empty() || paths.home.empty() || FlowSuppressed(footprint.record)) {
    return result;
  }
  RetireRecord record = footprint.record.value_or(RetireRecord());
  // Every change below is written ahead; a record that cannot be saved
  // stops the run before the next change (Fable r1 #4).
  const auto abort_run = [&result] {
    result.aborted = true;
    result.record_failed = true;
    result.failures.push_back(kRecordFailure);
    return result;
  };
  const auto save = [&paths, &record] {
    return WriteRecord(paths.support, record);
  };

  if (plan.needs_consent) {
    record.asked_at = now;
    record.state = RetireState::kPending;
    if (!save()) {
      return abort_run();
    }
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
      return result;
    }
  }

  // The dialog or the notice names unverified copies: each once, a running
  // one at most every kAskAgainAfter.
  if (plan.Has(Step::kReportUnverified) ||
      (plan.needs_consent &&
       (!plan.unverified_bundles.empty() || plan.unverified_running))) {
    for (const base::FilePath& path : plan.unverified_bundles) {
      AddUnique(record.unverified_reported, path);
    }
    if (plan.unverified_running) {
      record.unverified_noticed_at = now;
    }
  }

  bool record_failed = false;
  if (plan.Has(Step::kUnloadLoginItem) &&
      !UnloadAndBackUp(
          paths.login_item_plist,
          [](std::string_view contents) {
            return IsDesktopLoginItem(contents);
          },
          paths, os, record, &RetireRecord::login_item,
          /*unload_job=*/!footprint.unverified_running, &record_failed)) {
    if (record_failed) {
      return abort_run();
    }
    result.failures.push_back(
        base::StrCat({"Couldn't remove the old app's login item at ",
                      paths.login_item_plist.value(), "."}));
  }
  if (plan.Has(Step::kRemoveLegacyAgent) &&
      !UnloadAndBackUp(
          paths.legacy_agent_plist, [](std::string_view) { return true; },
          paths, os, record, &RetireRecord::legacy_agent,
          /*unload_job=*/!footprint.unverified_running, &record_failed)) {
    if (record_failed) {
      return abort_run();
    }
    result.failures.push_back(
        base::StrCat({"Couldn't remove the old app's launch agent at ",
                      paths.legacy_agent_plist.value(), "."}));
  }

  if (plan.Has(Step::kStopSupervisingDesktop)) {
    const std::optional<std::string> contents =
        ReadSmallRegularFile(paths.backend_plist, kPlistLimit);
    const std::optional<std::string> rewritten =
        contents ? WithoutDesktopSupervision(*contents) : std::nullopt;
    const std::optional<base::FilePath> backup =
        rewritten
            ? BackupPathFor(paths.backend_plist, BackupDirectory(paths.support))
            : std::nullopt;
    if (rewritten && !backup) {
      result.failures.push_back(
          "Couldn't update Magican's background service, so it may still "
          "reopen the old app.");
    } else if (rewritten) {
      const std::optional<MovedPlist> previous = record.backend_plist;
      record.backend_plist = MovedPlist{paths.backend_plist, *backup};
      if (!save()) {
        return abort_run();
      }
      if (!CopyFileTo(paths.backend_plist, *backup) ||
          !AtomicReplaceFile(paths.backend_plist, *rewritten, 0644)) {
        record.backend_plist = previous;
        save();
        result.failures.push_back(
            "Couldn't update Magican's background service, so it may still "
            "reopen the old app.");
      } else {
        ReloadBackend(paths, os, result);
      }
    }
  }

  for (const base::FilePath& bundle : plan.bundles_to_trash) {
    // Re-checked now: still Desktop, still signed, and its real path still
    // inside a real Applications folder (Fable r1 #6, #7).
    const std::optional<base::FilePath> real =
        ResolvedRemovableBundle(bundle, paths.home);
    if (!real || !IsDesktopIdentifier(os.BundleIdentifier(*real)) ||
        !os.IsSignedDesktop(*real)) {
      continue;
    }
    // Write ahead: `to` stays empty until the move is done.
    record.trashed.push_back({*real, base::FilePath()});
    if (!save()) {
      record.trashed.pop_back();
      return abort_run();
    }
    if (std::optional<base::FilePath> trashed = os.MoveToTrash(*real)) {
      record.trashed.back().to = std::move(*trashed);
    } else {
      record.trashed.pop_back();
      result.failures.push_back(
          base::StrCat({"Couldn't move ", DialogPath(*real),
                        " to the Trash. Drag it there from Applications."}));
      AddUnique(record.left_in_place, bundle);
    }
    if (!save()) {
      return abort_run();
    }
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
    if (!save()) {
      return abort_run();
    }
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
  record.state = RetireState::kDone;
  if (!save()) {
    return abort_run();
  }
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
  std::optional<RetireRecord> loaded = ReadRecord(paths.support);
  if (!loaded) {
    // Reported, not silently ignored (Fable r1 #2).
    result.failures.push_back(
        "There is no record of replacing the old Magican on this Mac, so "
        "there is nothing to restore.");
    return result;
  }
  RetireRecord& record = *loaded;
  if (record.state == RetireState::kRolledBack) {
    return result;
  }
  // Each restored item leaves the record, and the record is saved after
  // every step, so a later run resumes whatever is left (Fable r1 #2).
  const auto save = [&paths, &record] {
    return WriteRecord(paths.support, record);
  };
  record.state = RetireState::kRollbackPartial;
  if (!save()) {
    result.aborted = true;
    result.record_failed = true;
    result.failures.push_back(kRecordFailure);
    return result;
  }
  bool markers_restored = false;
  for (RollbackStep step : PlanRollback(record)) {
    switch (step) {
      case RollbackStep::kRestoreMarkers: {
        std::vector<MarkerPrior> left;
        for (const MarkerPrior& prior : record.markers) {
          if (RestoreOwnerMarker(prior)) {
            markers_restored = true;
          } else {
            left.push_back(prior);
            result.failures.push_back(
                base::StrCat({"Couldn't restore ", prior.path.value(), "."}));
          }
        }
        record.markers = std::move(left);
        break;
      }
      case RollbackStep::kPutBackBundles: {
        std::vector<TrashedBundle> left;
        for (const TrashedBundle& bundle : record.trashed) {
          // A move written ahead but never made: the bundle is where it was.
          if (bundle.to.empty() ? PathPresent(bundle.from)
                                : os.PutBack(bundle)) {
            continue;
          }
          left.push_back(bundle);
          result.failures.push_back(base::StrCat(
              {"Couldn't put ", DialogPath(bundle.from),
               " back from the Trash. Use Put Back in the Trash."}));
        }
        record.trashed = std::move(left);
        break;
      }
      case RollbackStep::kRestoreLoginItem:
      case RollbackStep::kRestoreLegacyAgent: {
        std::optional<MovedPlist>& moved =
            step == RollbackStep::kRestoreLoginItem ? record.login_item
                                                    : record.legacy_agent;
        // Files only: launchd loads them at the next login, so Desktop never
        // starts here while this browser still holds :3017 (Fable r1 #1).
        // A move written ahead but never made left the original in place.
        const bool restored =
            (!PathPresent(moved->backup) && PathPresent(moved->original)) ||
            RestoreFromBackup(*moved, /*overwrite=*/false);
        if (restored) {
          moved.reset();
        } else {
          result.failures.push_back(base::StrCat(
              {"Couldn't restore ", moved->original.value(), "."}));
        }
        break;
      }
      case RollbackStep::kUnregisterLoginItem:
        if (os.UnregisterLoginItem()) {
          record.registered_login_item = false;
        } else {
          result.failures.push_back(
              "Magican couldn't remove itself from the login items. Turn it "
              "off in System Settings, General, Login Items.");
        }
        break;
      case RollbackStep::kRestoreBackendPlist: {
        const std::optional<std::string> original =
            ReadSmallRegularFile(record.backend_plist->backup, kPlistLimit);
        if (!original) {
          // Written ahead but never changed: the plist is as it was.
          if (!PathPresent(record.backend_plist->backup)) {
            record.backend_plist.reset();
          } else {
            result.failures.push_back(
                "Couldn't read the saved settings of Magican's background "
                "service.");
          }
          break;
        }
        const std::optional<base::FilePath> watched =
            SupervisedDesktopBundle(*original);
        // Never point the supervisor at a path that is not the old app now
        // (desktop_app.rs would refuse it anyway). Kept for a retry once the
        // old app is reinstalled.
        if (!watched || !IsDesktopIdentifier(os.BundleIdentifier(*watched))) {
          result.failures.push_back(
              "Magican's background service was left as it is: the app it "
              "watched is not the old Magican now. Reinstall the old app, "
              "then restore again.");
          break;
        }
        if (!RestoreFromBackup(*record.backend_plist, /*overwrite=*/true)) {
          result.failures.push_back(
              "Couldn't restore Magican's background service settings.");
          break;
        }
        record.backend_plist.reset();
        if (!save()) {
          break;
        }
        // Last: its supervisor may launch the old app after its boot grace,
        // by which time the markers are back.
        ReloadBackend(paths, os, result);
        break;
      }
      case RollbackStep::kRestartBrowser:
        break;
    }
    if (!save()) {
      result.aborted = true;
      result.record_failed = true;
      result.failures.push_back(kRecordFailure);
      return result;
    }
  }
  // Rolled back only when nothing is left (Fable r1 #2).
  const bool complete = record.markers.empty() && record.trashed.empty() &&
                        !record.login_item && !record.legacy_agent &&
                        !record.backend_plist && !record.registered_login_item;
  if (complete) {
    record.state = RetireState::kRolledBack;
    record.left_in_place.clear();
  }
  if (!save()) {
    result.aborted = true;
    result.record_failed = true;
    result.failures.push_back(kRecordFailure);
    return result;
  }
  result.rolled_back = complete;
  // The host gateway and Edge drop ownership only on a fresh start.
  result.restart_browser = markers_restored;
  return result;
}

}  // namespace magican::desktop_retire
