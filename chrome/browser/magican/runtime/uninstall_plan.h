// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_UNINSTALL_PLAN_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_UNINSTALL_PLAN_H_

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/types/expected.h"
#include "base/values.h"

// Uninstall's plan and the rules for what it may delete (P2-02 slice 5):
// Tauri's cleanup_plan (cleanup.rs:41-84) verbatim, the paths Tauri
// resolves, and the browser's containment and never-delete rules. Nothing
// here runs a child; uninstall_runner.h runs the plan.
namespace magican::runtime {

// CleanupStep (cleanup.rs:24-39), in the order cleanup_plan returns them.
enum class UninstallStep {
  kStopRemoveContainer,
  kRemoveImage,
  kRemoveLaunchAgent,
  // Unregisters the native service and removes its install prefix.
  kRemoveInstalledTools,
  // The desktop app's clean-quit marker (magic-supervisor's desktop watch).
  kRemoveQuitMarker,
  kStopNativeService,
  kWarnForeignNativeService,
  kRemoveDataDirs,
  kReseedAndStartNative,
  kRemoveManifest,
};

// The modes Settings offers (cleanup.rs:5-9, Settings.svelte:2221-2228).
inline constexpr char kUninstallToolsAndData[] = "tools-and-data";
inline constexpr char kUninstallOnlyTools[] = "only-tools";
inline constexpr char kUninstallOnlyData[] = "only-data";

// cleanup_plan (cleanup.rs:41-84), verbatim: the steps for `mode`. A
// service writing into the data folder is stopped or unregistered before
// the data goes. `native` is the manifest's runtime being the native
// install; `native_service_ours` is !pre_existing.native_service. An
// unknown mode is Tauri's error text.
base::expected<std::vector<UninstallStep>, std::string>
UninstallPlan(std::string_view mode, bool native, bool native_service_ours);

// tools-and-data and only-data remove the data folders (cleanup.rs:59-71).
// only-tools keeps them, so it asks for neither the word nor the review.
bool UninstallModeRemovesData(std::string_view mode);

// The word the user types to confirm removing data (commands.rs:1557-1560,
// Settings.svelte:1343,2747), and Tauri's two refusals.
inline constexpr char kUninstallConfirmation[] = "DELETE";
inline constexpr char kUninstallConfirmationRequired[] =
    "Type DELETE to confirm permanent data removal.";
inline constexpr char kDataFoldersChangedError[] =
    "The data folders changed. Close this dialog and review the current "
    "folders before uninstalling.";

// uninstall's arguments (commands.rs:1550-1555, Settings.svelte:1347-1351):
// {"mode": <one of the three modes>}, and for a mode that removes data, as
// This Mac sends them, `confirmation` (the word the user typed) and
// `approvedDataPaths` (the folders get_uninstall_data_paths showed the
// user, uninstall_runner.h). Tauri takes any mode and refuses an unknown one
// after reading the manifest; the browser refuses it before a click is
// spent. A wrong type, or any other key, is refused as serde refuses it.
struct UninstallRequest {
  std::string mode;
  std::optional<std::string> confirmation;
  std::optional<std::vector<std::string>> approved_data_paths;
};

// Bounds on the review a page may send. The manifest records one data
// folder per install (setup_records.h), so a list longer than
// kMaxApprovedDataPaths can never be the reviewed one.
inline constexpr size_t kMaxConfirmationBytes = 64;
inline constexpr size_t kMaxApprovedDataPaths = 64;
inline constexpr size_t kMaxDataPathBytes = 4096;

std::optional<UninstallRequest> ParseUninstallArgs(const base::Value* args);

// root_was_removed (cleanup.rs:86-97): `root`, or its canonical form taken
// before the deletion, is a removed directory or inside one.
bool RootWasRemoved(const base::FilePath& root,
                    const std::optional<base::FilePath>& canonical_root,
                    const std::vector<base::FilePath>& removed);

// is_strictly_under (cleanup.rs:290-294), by whole path components: inside
// `base` and not `base` itself.
bool IsStrictlyUnder(const base::FilePath& path, const base::FilePath& base);

// desktop_quit_marker_path (config.rs:913-928): MAGICIAN_DESKTOP_QUIT_MARKER
// trimmed when it is not blank, else <support>/desktop-app.quit.
base::FilePath DesktopQuitMarkerPath(
    const std::optional<std::string>& env_override,
    const base::FilePath& support_dir);

// The legacy autostart agent remove_launch_agent removes
// (cleanup.rs:374-376): <home>/Library/LaunchAgents/dev.magician.desktop.plist.
base::FilePath LegacyLaunchAgentPlistPath(const base::FilePath& home);

// root_from_macos_plist (native_runtime.rs:1434-1442): MAGICIAN_ROOT_DIR's
// <string>, XML-unescaped; nullopt when missing or empty.
std::optional<base::FilePath> RuntimeRootFromPlist(std::string_view plist);
std::optional<base::FilePath> PrivateRunDirFromPlist(std::string_view plist);

// Where uninstall may delete, and what it never deletes.
struct UninstallRoots {
  UninstallRoots();
  UninstallRoots(const UninstallRoots&);
  UninstallRoots& operator=(const UninstallRoots&);
  ~UninstallRoots();

  // The home directory, canonicalised as remove_data_dirs does
  // (cleanup.rs:306-307). Every data folder, plist, marker and the manifest
  // must lie strictly under it. Empty when the home is unknown.
  base::FilePath home;
  // Never deleted, nor anything in them, nor a folder that holds one:
  // <support>/run (the runtime-lifecycle owner marker, the run/ locks,
  // settings.sock, credential.sock), <support>/app-owners (the Apps owner
  // marker and owner.lock) and the browser's own bundle, each as given and
  // canonicalised.
  std::vector<base::FilePath> protected_paths;
  // Every runtime root's run/ folder (X1 r2 I5), as given and with the root
  // canonicalised: the configured runtime root, the default
  // <home>/MagicianNotes and the service's registered root. Each holds
  // that runtime's host-gateway and Edge owner markers, locks, sockets and
  // token. Never deleted, nor anything in one. A folder that holds one may
  // go, but its tree keeps the run/ wherever it meets it, at any depth.
  std::vector<base::FilePath> runtime_run_dirs;
};

// The roots for `home`, `support_dir` and `browser_bundle` (empty to leave
// it out). Blocking: it resolves symlinks.
UninstallRoots UninstallRootsFor(
    const base::FilePath& home,
    const base::FilePath& support_dir,
    const base::FilePath& browser_bundle,
    std::optional<base::FilePath> private_run_dir_for_testing = std::nullopt);

// Adds `root`'s run/ folder to `roots->runtime_run_dirs`, as given and with
// `root` canonicalised. Nothing for an empty or relative root. Blocking: it
// resolves symlinks.
void ProtectUninstallPath(const base::FilePath& path, UninstallRoots* roots);

void ProtectRuntimeRoot(const base::FilePath& root, UninstallRoots* roots);

// What one deletion removes.
enum class DeletionKind {
  // A directory and what it holds, except what a tree never loses: a `run`
  // folder directly in it (the runtime root's owner markers, locks, sockets
  // and token), every runtime root's run/ and every protected path at any
  // depth (UninstallRoots, matched by file identity, so a nested registered
  // root keeps its run/; X1 r2 I5), every symlink passed on the way to a
  // runtime root's run/, each hop of a chain included (so the kept run/
  // stays reachable; self x1r2 m2, X3 I5), every *.app bundle at any depth,
  // and anything on another volume. Other symlinks inside are removed, never
  // followed. When such a route cannot be followed to its end (a loop, or
  // more than 40 links), no tree is deleted: Delete answers an error.
  kTree,
  // A symlink itself, never what it points to.
  kLink,
  // One file.
  kFile,
};

// A file's identity as lstat gives it: st_dev and st_ino.
struct LinkIdentity {
  friend bool operator==(const LinkIdentity&, const LinkIdentity&) = default;

  uint64_t device = 0;
  uint64_t inode = 0;
};

struct DeletionTarget {
  DeletionKind kind = DeletionKind::kFile;
  // Canonical: the directory or file itself, or the link's own location
  // (its canonical parent and its name).
  base::FilePath path;
  // A linked data folder (ResolveDataDir's kLink, the Tauri rule): the
  // link's identity when it was checked (self c1-1530 r1 m4). Delete
  // unlinks it only while the entry at `path` still has that identity;
  // otherwise that step fails with kLinkChangedError and nothing is
  // unlinked. False for every other target.
  bool unlink_only_if_unchanged = false;
  LinkIdentity checked_link;
};

// Delete's error when a linked data folder is no longer the link that was
// checked: swapped, or a parent folder swapped, since ResolveDataDir.
inline constexpr char kLinkChangedError[] =
    "it changed after it was checked, so it was left in place";

// Why a path is not deleted.
enum class DeletionRefusal {
  // It does not exist or cannot be resolved: skipped quietly, as Tauri's
  // failed canonicalize() or NotFound is.
  kNothingThere,
  // The manifest's text holds "..", Tauri's own refusal (cleanup.rs:331).
  kDotDot,
  // Not strictly under the home directory (or, for the install prefix, the
  // home directory or one of its ancestors).
  kOutsideRoots,
  // A protected path, inside one or holding one; a runtime root's run/ or
  // inside one; any of these by file identity, however the path spells it;
  // an app bundle or inside one; a `run` folder or something directly in
  // one.
  kNeverDeleted,
  // A data folder that is a symlink on a runtime root's route: the root
  // itself or any hop of the link chain to its run/ (C1, 2 Dec 15:30).
  // Unlinking it would leave that run/ where nothing points. Also any
  // symlinked data folder while such a route cannot be followed to its end.
  kLinkOnRuntimeRoute,
};

// The words Tauri's REFUSED lines end with, such as "(not under home
// directory)".
std::string_view DeletionRefusalReason(DeletionRefusal refusal);

// One manifest data folder (remove_data_dirs, cleanup.rs:317-350): it must
// exist and be absolute; its text must not hold ".." or a "." component;
// what is deleted must lie strictly under the home directory and not be
// never-deleted. Trailing separators are dropped before the final
// component is looked at without following it, so a symlink, written as
// "<link>" or "<link>/", is a kLink: the link goes, never its target,
// wherever it points (self s5 r1 I1). A symlink on a runtime root's route
// is refused instead (kLinkOnRuntimeRoute), never unlinked. Anything else
// is a kTree of its canonical path. Blocking.
base::expected<DeletionTarget, DeletionRefusal> ResolveDataDir(
    std::string_view dir,
    const UninstallRoots& roots);

// A fixed file uninstall removes (the LaunchAgent plists, the quit marker,
// the manifest): absolute, without "." or "..", located (canonical parent
// plus name) strictly under the home directory and not never-deleted.
// Trailing separators are dropped first. A symlink is a kLink, anything
// else a kFile. Blocking.
base::expected<DeletionTarget, DeletionRefusal> ResolveFile(
    const base::FilePath& path,
    const UninstallRoots& roots);

// The native install prefix, once Tauri's identity check has passed
// (cleanup.rs:430-439): absolute, without "." or "..", neither the home
// directory nor one of its ancestors, nor `/`, and not never-deleted.
// Trailing separators are dropped first, so a symlinked prefix, with or
// without a final "/", is a kLink, as Rust's remove_dir_all removes the
// link itself (self s5 r1 I1). Blocking.
base::expected<DeletionTarget, DeletionRefusal> ResolveInstallPrefix(
    const base::FilePath& prefix,
    const UninstallRoots& roots);

// What a deletion did.
struct DeletionResult {
  DeletionResult();
  DeletionResult(const DeletionResult&);
  DeletionResult& operator=(const DeletionResult&);
  ~DeletionResult();

  bool ok = false;
  // Nothing was there (ENOENT on the path itself).
  bool not_found = false;
  // What a kTree kept (see DeletionKind::kTree). The tree's own directory
  // stays when it kept anything.
  int kept = 0;
  // The first failure, one line, when !ok. A tree stops at it, as
  // remove_dir_all does.
  std::string error;
};

// Deletes `target` as resolved against `roots`, whose protected paths and
// runtime run/ folders a tree keeps. Its parent is opened by its canonical
// path; below that every step is relative to an open directory with
// O_NOFOLLOW or AT_SYMLINK_NOFOLLOW, so no symlink in the target is ever
// followed. The caller resolves right before it deletes; a same-user
// process that swaps a parent folder for a link in between is not defended
// against, except for a linked data folder, which is unlinked only while
// it is the link that was checked (unlink_only_if_unchanged). Blocking.
DeletionResult Delete(const DeletionTarget& target,
                      const UninstallRoots& roots);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_UNINSTALL_PLAN_H_
