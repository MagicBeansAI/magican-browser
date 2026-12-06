// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_PLAN_H_
#define CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_PLAN_H_

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"

// The Tauri Desktop's retirement (design-C1impl-tauri-retire.md): what the
// browser finds of Desktop on disk and in the OS, and what it does about it.
// Pure: no file, process or AppKit access, so the unit tests use synthetic
// fixtures only.
namespace magican::desktop_retire {

// tauri.conf.json:5. The browser is kBrowserBundleId; the helper is
// ai.magicbeans.magican.desktop-helper and is never Desktop.
inline constexpr char kDesktopBundleId[] = "ai.magicbeans.magican.desktop";
inline constexpr char kBrowserBundleId[] = "ai.magicbeans.magican";

// Desktop's executable in any build (magic-supervisor desktop_app.rs
// DESKTOP_BINARY_NAMES).
inline constexpr std::array<std::string_view, 2> kDesktopExecutableNames = {
    "magician-desktop", "magician-desktop.bin"};

// tauri-plugin-autostart's LaunchAgent (auto-launch 0.5.0 macos.rs:87-106):
// ~/Library/LaunchAgents/<productName>.plist, Label <productName>.
inline constexpr char kLoginItemLabel[] = "Magican";
inline constexpr char kLoginItemPlistName[] = "Magican.plist";
// The legacy autostart agent (cleanup.rs:374-376).
inline constexpr char kLegacyAgentPlistName[] = "dev.magician.desktop.plist";

// Supervisor flags (magic-supervisor desktop_app.rs apply_flag).
inline constexpr char kDesktopAppFlag[] = "--desktop-app";
inline constexpr char kDesktopLogFlag[] = "--desktop-log";
inline constexpr char kManageDesktopFlag[] = "--manage-desktop";
inline constexpr char kManageDesktopOff[] = "--manage-desktop=0";
inline constexpr char kDesktopQuitMarkerFlag[] = "--desktop-quit-marker";

// Under <support> (runtime::SupportDirectory): the record and the plist
// backups rollback restores.
inline constexpr char kRetirementDirectory[] = "retirement";
inline constexpr char kRecordFile[] = "desktop-retire.json";
inline constexpr char kBackupDirectory[] = "backup";

// Command-line switches. --magican-keep-desktop skips retirement for this
// run (coexistence checkpoints, dev machines). --magican-restore-desktop
// runs the rollback instead.
inline constexpr char kKeepDesktopSwitch[] = "magican-keep-desktop";
inline constexpr char kRestoreDesktopSwitch[] = "magican-restore-desktop";

// "Not Now" asks again after this long.
inline constexpr base::TimeDelta kAskAgainAfter = base::Hours(24);

// The one line every owner marker reader accepts (host token_files.cc,
// edge_host.cc, apps_owner owner_store.cc, runtime lifecycle_owner.cc).
inline constexpr char kBrowserMarkerContents[] = "browser\n";

// ---------------------------------------------------------------------------
// XML plist text, as Desktop and auto-launch write it.

// The XML-unescaped <string> items of the ProgramArguments array. Empty when
// there is none.
std::vector<std::string> PlistProgramArguments(std::string_view plist);

// The XML-unescaped <string> after <key>`key`</key>, whitespace between
// them allowed. nullopt when missing.
std::optional<std::string> PlistStringValue(std::string_view plist,
                                            std::string_view key);

// <key>Disabled</key><true/>, whitespace ignored.
bool PlistDisabled(std::string_view plist);

// The last path component is one of kDesktopExecutableNames.
bool IsDesktopExecutablePath(std::string_view path);

// `<X>.app` for `<X>.app/Contents/MacOS/<bin>`, else nullopt.
std::optional<base::FilePath> BundleOfExecutable(const base::FilePath& path);

// Desktop's login item: Label kLoginItemLabel and ProgramArguments[0] a
// Desktop executable. The browser, now also "Magican", never writes this
// plist; matching the executable keeps any future one of its own safe.
bool IsDesktopLoginItem(std::string_view plist);

// The backend LaunchAgent's ProgramArguments name a --desktop-app bundle
// (either spelling) or do not turn desktop management off.
bool SupervisesDesktop(std::string_view backend_plist);

// The --desktop-app bundle the backend plist records, if any.
std::optional<base::FilePath> SupervisedDesktopBundle(
    std::string_view backend_plist);

// The --desktop-quit-marker the backend plist records, if any: the clean-quit
// marker that supervisor watches instead of the default.
std::optional<base::FilePath> SupervisorQuitMarker(
    std::string_view backend_plist);

// The backend plist with --desktop-app, --desktop-log (and their values)
// and every --manage-desktop flag removed from ProgramArguments, and
// kManageDesktopOff appended. Every other byte is kept, and the other
// arguments keep their original escaping. nullopt when there is no
// ProgramArguments array, or when the plist already supervises nothing.
std::optional<std::string> WithoutDesktopSupervision(
    std::string_view backend_plist);

// By text only: under /Applications or <home>/Applications, not
// translocated, not in a Trash. Necessary, never sufficient: the file layer
// also requires the resolved real path to be inside a real (not symlinked)
// Applications folder (ResolvedRemovableBundle, Fable r1 #6).
bool IsRemovableLocation(const base::FilePath& bundle,
                         const base::FilePath& home);

// A location that is not an installed copy at all: a Trash or a Gatekeeper
// translocation. A read-only disk image is ignored by the file layer
// (statfs). Any other /Volumes copy counts as installed (Fable r1 #5).
bool IsIgnoredLocation(const base::FilePath& bundle,
                       const base::FilePath& home);

// A path as the consent dialog may show it: control characters, Unicode
// line and paragraph separators and bidirectional controls removed, and at
// most kMaxDialogPathChars characters, the middle elided (Fable r1 #7).
inline constexpr size_t kMaxDialogPathChars = 120;
std::string DialogPath(const base::FilePath& path);

// ---------------------------------------------------------------------------
// The record (<support>/retirement/desktop-retire.json). Names and paths
// only: never a key, token or setting value.

enum class RetireState {
  // Desktop was found and the user has not answered yet.
  kPending,
  // "Not Now": asked again after kAskAgainAfter.
  kDeclined,
  kDone,
  // --magican-restore-desktop restored everything. Nothing of retirement
  // runs again, not even a silent marker write, until the record is
  // deleted (Fable r1 #3).
  kRolledBack,
  // A rollback that left something to restore: suppressed like kRolledBack,
  // and the next --magican-restore-desktop resumes it (Fable r1 #2).
  kRollbackPartial,
};

enum class OwnerMarker {
  // <support>/run/runtime-lifecycle.owner
  kRuntimeLifecycle,
  // <runtime root>/run/host-gateway.owner
  kHostGateway,
  // <runtime root>/run/edge-client.owner
  kEdgeClient,
  // <Desktop app data>/app-owners/active-owner
  kAppsOwner,
};

inline constexpr std::array<OwnerMarker, 4> kAllOwnerMarkers = {
    OwnerMarker::kRuntimeLifecycle, OwnerMarker::kHostGateway,
    OwnerMarker::kEdgeClient, OwnerMarker::kAppsOwner};

std::string_view OwnerMarkerName(OwnerMarker marker);
std::optional<OwnerMarker> OwnerMarkerFromName(std::string_view name);

// One marker before retirement wrote it, for rollback.
struct MarkerPrior {
  MarkerPrior();
  MarkerPrior(OwnerMarker marker,
              base::FilePath path,
              std::optional<std::string> contents);
  MarkerPrior(const MarkerPrior&);
  MarkerPrior& operator=(const MarkerPrior&);
  MarkerPrior(MarkerPrior&&);
  MarkerPrior& operator=(MarkerPrior&&);
  ~MarkerPrior();

  friend bool operator==(const MarkerPrior&, const MarkerPrior&) = default;

  OwnerMarker marker = OwnerMarker::kRuntimeLifecycle;
  base::FilePath path;
  // nullopt: there was no file.
  std::optional<std::string> contents;
};

struct TrashedBundle {
  friend bool operator==(const TrashedBundle&, const TrashedBundle&) = default;

  base::FilePath from;
  // Empty while the move is only intended (written ahead, Fable r1 #4).
  base::FilePath to;
};

// A moved LaunchAgent plist: where it was and its copy under backup/.
struct MovedPlist {
  friend bool operator==(const MovedPlist&, const MovedPlist&) = default;

  base::FilePath original;
  base::FilePath backup;
};

struct RetireRecord {
  RetireRecord();
  RetireRecord(const RetireRecord&);
  RetireRecord& operator=(const RetireRecord&);
  RetireRecord(RetireRecord&&);
  RetireRecord& operator=(RetireRecord&&);
  ~RetireRecord();

  RetireState state = RetireState::kPending;
  // The last consent dialog, or null.
  base::Time asked_at;
  std::vector<TrashedBundle> trashed;
  // Desktop copies that were found but not removable (a build folder,
  // Downloads), reported once and then left alone.
  std::vector<base::FilePath> left_in_place;
  std::optional<MovedPlist> login_item;
  std::optional<MovedPlist> legacy_agent;
  // The backend plist as it was, before WithoutDesktopSupervision.
  std::optional<MovedPlist> backend_plist;
  std::vector<MarkerPrior> markers;
  // The browser registered itself as a login item (SMAppService).
  bool registered_login_item = false;
  // Desktop's login item was on when it was moved: the browser registers
  // itself, also when a crash interrupted that and a later run resumes.
  bool login_item_enabled = false;
  // Copies with Desktop's ID but not its signature that a notice or the
  // dialog already named, and when a running one was last noticed: each is
  // reported once, a running one at most every kAskAgainAfter (Fable r2-2).
  std::vector<base::FilePath> unverified_reported;
  base::Time unverified_noticed_at;
};

// kRolledBack or kRollbackPartial: retirement does nothing at all.
bool FlowSuppressed(const std::optional<RetireRecord>& record);

std::string SerializeRecord(const RetireRecord& record);
// nullopt for anything that is not a version 1 record.
std::optional<RetireRecord> ParseRecord(std::string_view json);

// ---------------------------------------------------------------------------
// Detection and the plan.

struct DesktopBundle {
  friend bool operator==(const DesktopBundle&, const DesktopBundle&) = default;

  base::FilePath path;
  bool removable = false;
};

struct MarkerState {
  MarkerState();
  MarkerState(const MarkerState&);
  MarkerState& operator=(const MarkerState&);
  ~MarkerState();

  OwnerMarker marker = OwnerMarker::kRuntimeLifecycle;
  base::FilePath path;
  // False when the marker's folder is missing (a runtime root that setup
  // has not created yet): nothing is written there.
  bool location_available = false;
  // nullopt: no file.
  std::optional<std::string> contents;
};

// Everything detection found. Paths are absolute.
struct Footprint {
  Footprint();
  Footprint(const Footprint&);
  Footprint& operator=(const Footprint&);
  ~Footprint();

  // Installed Desktop copies, identifier verified, the browser's own bundle
  // and ignored locations already left out.
  std::vector<DesktopBundle> bundles;
  bool running = false;
  // Contents of LaunchAgents/Magican.plist when it is Desktop's
  // (IsDesktopLoginItem).
  std::optional<std::string> login_item_plist;
  bool legacy_agent_present = false;
  // Contents of the backend LaunchAgent plist, when it exists.
  std::optional<std::string> backend_plist;
  // The bundle the backend supervises carries kDesktopBundleId now.
  bool supervised_bundle_is_desktop = false;
  // Copies with Desktop's ID that fail Desktop's code signature (a local dev
  // build, or a planted bundle): never quit, moved or trusted, but named in
  // the dialog or a notice (Fable r2-2).
  std::vector<base::FilePath> unverified_bundles;
  // Such a copy (or an unbundled build) is running: the owner markers wait
  // until it has quit.
  bool unverified_running = false;
  // Either of the above.
  bool unverified_present = false;
  std::vector<MarkerState> markers;
  std::optional<RetireRecord> record;
  // When detection ran.
  base::Time collected_at;
};

enum class Step {
  kWriteQuitMarker,
  kQuitDesktop,
  kUnloadLoginItem,
  kRemoveLegacyAgent,
  kStopSupervisingDesktop,
  kTrashBundles,
  kWriteOwnerMarkers,
  kRegisterLoginItem,
  kRestartBrowser,
  // Silent path only: name unverified copies in a notice (the dialog names
  // them itself).
  kReportUnverified,
};

enum class PromptDecision {
  kAsk,
  // Declined less than kAskAgainAfter ago.
  kWait,
  // Rolled back.
  kNever,
};

struct RetirePlan {
  RetirePlan();
  RetirePlan(const RetirePlan&);
  RetirePlan& operator=(const RetirePlan&);
  ~RetirePlan();

  // In execution order.
  std::vector<Step> steps;
  // Any step that quits, unloads, rewrites or moves something of Desktop's.
  bool needs_consent = false;
  std::vector<base::FilePath> bundles_to_trash;
  // Found but not removable, and not yet reported.
  std::vector<base::FilePath> bundles_left_in_place;
  // Any bundle with Desktop's ID was found, verified or not, removable or
  // not: the dialog never says the old app "was replaced" then (Fable r1
  // #5, r2-2).
  bool desktop_bundle_found = false;
  // Copies with Desktop's ID but not its signature, all of them, and
  // whether one is running.
  std::vector<base::FilePath> unverified_bundles;
  bool unverified_running = false;
  std::vector<OwnerMarker> markers_to_write;

  bool Has(Step step) const;
  bool empty() const { return steps.empty(); }
};

// Whether any of Desktop is still installed, running or registered. A copy
// already reported as left in place does not count.
bool DesktopPresent(const Footprint& footprint);

// The backend still supervises a bundle that is not Desktop any more: after
// a DMG drag, the browser itself at /Applications/Magican.app. A supervisor
// already running with those arguments (an older magic-supervisor without
// the bundle-ID check) would relaunch the browser after every quit. Until
// the backend is reloaded with consent, a fresh clean-quit marker written
// at each browser start makes it read the browser's quit as deliberate.
bool RelaunchGuardNeeded(const Footprint& footprint);

// The plan for `footprint`. With Desktop present, every step needs consent
// and the owner markers are written only after Desktop is stopped, in the
// same consented run. With nothing of Desktop left, only the missing owner
// markers are written, silently: nothing else would own those duties.
RetirePlan PlanRetirement(const Footprint& footprint);

// Whether to show the consent dialog now, given the record.
PromptDecision ShouldAsk(const std::optional<RetireRecord>& record,
                         base::Time now);

// What the consent dialog says for `plan`, as lines the macOS layer turns
// into localized strings (IDS_MAGICAN_RETIRE_DESKTOP_*), in order.
enum class ConsentLine {
  kQuitAndTrash,
  kTrash,
  kQuit,
  // The bundle is gone (a DMG drag) but its agents remain.
  kLeftovers,
  kLoginItemReplaced,
  kLoginItemRemoved,
  kServiceRestart,
  kBrowserRestart,
  kPermissions,
  // Followed by `left_in_place`.
  kLeftInPlace,
  // Followed by `unverified`: copies not signed by Magic Beans, unchanged.
  kUnverifiedCopies,
  // Such a copy is running; Magican takes over once it quits.
  kUnverifiedRunning,
};

struct ConsentContent {
  ConsentContent();
  ConsentContent(const ConsentContent&);
  ConsentContent& operator=(const ConsentContent&);
  ~ConsentContent();

  std::vector<ConsentLine> lines;
  // At most kMaxListedCopies paths, each DialogPath()-safe;
  // `more_left_in_place` when there were more.
  std::vector<std::string> left_in_place;
  bool more_left_in_place = false;
  // The same for unverified copies.
  std::vector<std::string> unverified;
  bool more_unverified = false;
};

// The notice the silent path shows for kReportUnverified: the same two
// lines, without the rest of the dialog.
ConsentContent UnverifiedNoticeFor(const RetirePlan& plan);

inline constexpr size_t kMaxListedCopies = 3;

ConsentContent ConsentContentFor(const RetirePlan& plan, bool desktop_running);

// What rollback does with `record`, in order.
// The markers go back first, so no Desktop can start under `browser`
// markers; the agent plists are restored as files only (launchd loads them
// at the next login), and the backend, whose supervisor may launch Desktop
// after its boot grace, is reloaded last (Fable r1 #1).
enum class RollbackStep {
  kRestoreMarkers,
  kPutBackBundles,
  kRestoreLoginItem,
  kRestoreLegacyAgent,
  kUnregisterLoginItem,
  kRestoreBackendPlist,
  kRestartBrowser,
};
std::vector<RollbackStep> PlanRollback(const RetireRecord& record);

// One hidden login item. An enabled SMAppService registration is removed
// only after that item is installed. call_register stays false: that
// registration can open windows, and a second launcher would start a
// second copy.
struct HiddenLoginItem {
  bool install_hidden = false;
  bool unregister_service = false;
  bool call_register = false;
};

inline HiddenLoginItem PlanHiddenLoginItem(bool service_enabled) {
  HiddenLoginItem plan;
  plan.install_hidden = true;
  plan.unregister_service = service_enabled;
  plan.call_register = false;
  return plan;
}

// True only when the hidden item is installed and the service was enabled.
// A failed insert leaves the service registration in place.
inline bool RemoveServiceAfterHiddenInstall(const HiddenLoginItem& plan,
                                            bool installed) {
  return installed && plan.install_hidden && plan.unregister_service &&
         !plan.call_register;
}

}  // namespace magican::desktop_retire

#endif  // CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_PLAN_H_
