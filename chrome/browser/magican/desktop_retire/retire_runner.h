// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_RUNNER_H_
#define CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_RUNNER_H_

#include <sys/types.h>

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "chrome/browser/magican/desktop_retire/retire_plan.h"

namespace magican::runtime {
class LaunchctlRunner;
}  // namespace magican::runtime

// Detection and execution of Desktop's retirement over an injectable OS
// seam (RetireOs), so the unit tests run the whole flow on temporary
// folders with a fake. Every function blocks: call on a MayBlock sequence.
namespace magican::desktop_retire {

// Where everything is. Empty paths are "unknown" and their steps are
// skipped.
struct RetirePaths {
  RetirePaths();
  RetirePaths(const RetirePaths&);
  RetirePaths& operator=(const RetirePaths&);
  ~RetirePaths();

  base::FilePath home;
  // runtime::SupportDirectory(home).
  base::FilePath support;
  // host::ResolveGatewayRuntimeRoot(); empty when there is none.
  base::FilePath runtime_root;
  // DesktopAppDataDirectory(home).
  base::FilePath app_data;
  // The browser's own bundle, never Desktop whatever its plist says.
  base::FilePath own_bundle;
  // runtime::DesktopQuitMarkerPath(MAGICIAN_DESKTOP_QUIT_MARKER, support).
  base::FilePath quit_marker;
  // runtime::LaunchAgentPlistPath(home): the backend LaunchAgent.
  base::FilePath backend_plist;
  // LoginItemPlistPath(home) and LegacyAgentPlistPath(home).
  base::FilePath login_item_plist;
  base::FilePath legacy_agent_plist;
};

// RetirePaths for `home`, `runtime_root` and `own_bundle`, with
// `quit_marker_override` as MAGICIAN_DESKTOP_QUIT_MARKER.
RetirePaths RetirePathsFor(
    const base::FilePath& home,
    const base::FilePath& runtime_root,
    const base::FilePath& own_bundle,
    const std::optional<std::string>& quit_marker_override);

// The OS operations retirement needs beyond files.
class RetireOs {
 public:
  virtual ~RetireOs() = default;

  // CFBundleIdentifier from <bundle>/Contents/Info.plist, never cached.
  virtual std::optional<std::string> BundleIdentifier(
      const base::FilePath& bundle) = 0;
  // `bundle` carries Desktop's code signature (Team ID 5DA85B4AXM and
  // identifier kDesktopBundleId, magican::os::IsSignedDesktopBundle). Only
  // such a bundle is shown, quit for, or moved (Fable r1 #7).
  virtual bool IsSignedDesktop(const base::FilePath& bundle) = 0;
  // The running process `pid` carries Desktop's code signature, checked on
  // the process, not on its bundle path (Fable r3-1;
  // magican::os::IsSignedDesktopProcess).
  virtual bool IsSignedDesktopProcess(pid_t pid) = 0;
  // Running Desktop instances whose process carries Desktop's signature,
  // live.
  virtual bool DesktopRunning() = 0;
  // Asks every such instance to quit, then force-quits those left after a
  // grace period. Never touches a process that fails the check (Fable
  // r2-2, r3-1). True when no verified instance is left.
  virtual bool QuitDesktop() = 0;
  // The bundle's new location in the Trash.
  virtual std::optional<base::FilePath> MoveToTrash(
      const base::FilePath& bundle) = 0;
  // Moves `bundle.to` back to `bundle.from`; false when `from` is taken.
  virtual bool PutBack(const TrashedBundle& bundle) = 0;
  // The browser as a login item (SMAppService.mainAppService).
  virtual bool RegisterLoginItem() = 0;
  virtual bool UnregisterLoginItem() = 0;
  virtual runtime::LaunchctlRunner& Launchctl() = 0;
  virtual uid_t Uid() = 0;
};

// One running app with Desktop's bundle ID, or an unbundled Desktop build
// (no ID, matched by executable name). Never this process.
struct RunningDesktopApp {
  friend bool operator==(const RunningDesktopApp&,
                         const RunningDesktopApp&) = default;

  pid_t pid = 0;
  // The bundle path LaunchServices reports; empty for none. After a DMG
  // drag it can be the browser's own bundle while the old process runs.
  base::FilePath bundle;
};

// What UI-thread probing found: LaunchServices' registered copies and the
// running instances.
struct BundleProbe {
  BundleProbe();
  BundleProbe(const BundleProbe&);
  BundleProbe& operator=(const BundleProbe&);
  ~BundleProbe();

  std::vector<base::FilePath> registered;
  std::vector<RunningDesktopApp> running;
};

// Everything PlanRetirement needs. Bundle candidates are the probe's,
// /Applications/Magican.app, <home>/Applications/Magican.app, the login
// item's bundle and the backend's recorded --desktop-app. A candidate that
// is `own_bundle` or inside it, in a Trash or translocation, on a read-only
// volume, or without identifier kDesktopBundleId is skipped. One with the
// identifier but not Desktop's code signature is kept in
// `unverified_bundles` (and `unverified_present`), never in `bundles`.
// The rest are Desktop bundles, removable only when
// ResolvedRemovableBundle accepts their real path.
Footprint CollectFootprint(const BundleProbe& probe,
                           const RetirePaths& paths,
                           RetireOs& os);

struct RunResult {
  RunResult();
  RunResult(const RunResult&);
  RunResult& operator=(const RunResult&);
  ~RunResult();

  // User-facing sentences for what did not work. Paths only, no contents.
  std::vector<std::string> failures;
  bool restart_browser = false;
  // Desktop could not be stopped, or the record could not be saved, so
  // nothing after that ran.
  bool aborted = false;
  // The abort was a record that could not be saved.
  bool record_failed = false;
  // A rollback that restored everything (state kRolledBack).
  bool rolled_back = false;
};

// Runs `plan` (made from `footprint`) and records it. Each step re-checks
// its precondition first, so a second run, or a run after a crash, does
// only what is left. With consent, Desktop is quit (live check, whatever
// the plan saw) before any marker is written; if it does not quit, nothing
// else runs. Every change is written ahead in the record (the backup path,
// the Trash move with an empty `to`, the marker's prior state) and the
// record is saved before the change; a save that fails aborts the run
// (`aborted`) before the next change. Nothing runs when the record says a
// rollback happened (FlowSuppressed).
RunResult RunRetirement(const RetirePlan& plan,
                        const Footprint& footprint,
                        const RetirePaths& paths,
                        RetireOs& os,
                        base::Time now);

// The clean-quit marker the backend's supervisor watches: its recorded
// --desktop-quit-marker, else `paths.quit_marker`.
base::FilePath SupervisorQuitMarkerPath(const Footprint& footprint,
                                        const RetirePaths& paths);

// RelaunchGuardNeeded's marker, written without consent: it is the
// supervisor's own "this quit was deliberate" file and changes nothing
// else. True when written or not needed.
bool WriteRelaunchGuard(const Footprint& footprint, const RetirePaths& paths);

// "Not Now": the record says declined, asked at `now`. Nothing else
// changes.
bool RecordDeclined(const std::optional<RetireRecord>& record,
                    const RetirePaths& paths,
                    base::Time now);

// --magican-restore-desktop. Markers first, then the bundles, the agent
// plists as files (launchd loads them at the next login), the browser's
// login item, and the backend last (Fable r1 #1). Each restored item leaves
// the record, which is saved after every step: the state is kRolledBack
// only when nothing is left, otherwise kRollbackPartial, which a later run
// resumes (Fable r1 #2). A missing record is reported as a failure; one
// already rolled back does nothing. `restart_browser` when a marker was
// restored.
RunResult RunRollback(const RetirePaths& paths, RetireOs& os);

}  // namespace magican::desktop_retire

#endif  // CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_RUNNER_H_
