// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_FILES_H_
#define CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_FILES_H_

#include <stddef.h>

#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "chrome/browser/magican/desktop_retire/retire_plan.h"

// The file half of Desktop's retirement: the record, the plist backups and
// the owner markers. POSIX only, no AppKit, so the unit tests run against
// temporary folders. Every function blocks. Nothing here logs a file's
// contents.
namespace magican::desktop_retire {

// <support>/retirement, <support>/retirement/desktop-retire.json and
// <support>/retirement/backup.
base::FilePath RetirementDirectory(const base::FilePath& support);
base::FilePath RecordPath(const base::FilePath& support);
base::FilePath BackupDirectory(const base::FilePath& support);

// <home>/Library/LaunchAgents/Magican.plist.
base::FilePath LoginItemPlistPath(const base::FilePath& home);
// <home>/Library/LaunchAgents/dev.magician.desktop.plist.
base::FilePath LegacyAgentPlistPath(const base::FilePath& home);
// Tauri's app_data_dir: <home>/Library/Application Support/
// ai.magicbeans.magican.desktop (host_group4.cc:245).
base::FilePath DesktopAppDataDirectory(const base::FilePath& home);

// Where each marker lives. `support` is runtime::SupportDirectory, `root`
// the host gateway's runtime root (empty when there is none), `app_data`
// DesktopAppDataDirectory.
base::FilePath OwnerMarkerPath(OwnerMarker marker,
                               const base::FilePath& run,
                               const base::FilePath& root,
                               const base::FilePath& app_data);

// A regular file that is not a symlink, at most `limit` bytes. nullopt when
// it is missing, larger, or anything else.
// One-release import of a verified legacy browser marker. Mode, inode and
// placement are checked independently of any retirement plan.
void MigrateLegacyOwnerMarker(OwnerMarker marker,
                              const base::FilePath& legacy_parent,
                              const base::FilePath& run);

std::optional<std::string> ReadSmallRegularFile(const base::FilePath& path,
                                                size_t limit);

// The record, or nullopt when it is missing or not a version 1 record.
std::optional<RetireRecord> ReadRecord(const base::FilePath& support);
// Writes the record 0600 under a 0700 retirement/ folder, atomically.
bool WriteRecord(const base::FilePath& support, const RetireRecord& record);

// Replaces `path` with `contents` through a temporary file in the same
// folder and a rename. The new file gets `mode`. A symlink at `path` is
// replaced, never followed.
bool AtomicReplaceFile(const base::FilePath& path,
                       std::string_view contents,
                       int mode);

// A unique, not yet existing path for `file` under `backup_dir` (created
// 0700), chosen before anything moves so it can be recorded first (write
// ahead, Fable r1 #4). nullopt when the folder cannot be made.
std::optional<base::FilePath> BackupPathFor(const base::FilePath& file,
                                            const base::FilePath& backup_dir);
// Moves `file` to `destination`, renaming when it can and copying then
// unlinking otherwise.
bool MoveFileTo(const base::FilePath& file, const base::FilePath& destination);
// Copies `file` (a regular file of at most 1 MiB) to `destination`
// atomically (temporary file, fsync, rename), mode 0600; `file` stays.
bool CopyFileTo(const base::FilePath& file, const base::FilePath& destination);

// The real path of `bundle` when the browser may move it to the Trash: the
// bundle itself is a real folder (not a symlink), and its resolved path is
// inside /Applications or <home>/Applications, each of which must itself be
// a real folder, not a symlink to elsewhere, and passes IsRemovableLocation.
// nullopt otherwise (Fable r1 #6).
std::optional<base::FilePath> ResolvedRemovableBundle(
    const base::FilePath& bundle,
    const base::FilePath& home);

// The path lies on a read-only volume (a mounted disk image).
bool OnReadOnlyVolume(const base::FilePath& path);

// Copies `moved.backup` back to `moved.original` with mode 0644, replacing
// whatever is there only when `overwrite`. False when the backup is gone or
// the original exists and `overwrite` is false.

// The marker's state as PlanRetirement reads it. A run/ folder that does
// not exist yet counts as available when its parent exists (it is created
// on write), except under an empty root. The runtime-lifecycle marker's
// support folder is always available (created on write).
MarkerState ReadOwnerMarker(OwnerMarker marker,
                            const base::FilePath& run,
                            const base::FilePath& root,
                            const base::FilePath& app_data);

// Writes `contents` into the marker with the checks its reader applies: the
// folder owned by this user and not group or other writable, on a volume
// that enforces ownership, not reached through a symlink at its last
// component, the file 0600, temporary file, fsync, rename and folder fsync.
// Creates <support> and <support>/run, a missing run/ under an existing
// runtime root, and the Apps folders (0700). Never creates a runtime root.
bool WriteOwnerMarker(OwnerMarker marker,
                      std::string_view contents,
                      const base::FilePath& run,
                      const base::FilePath& root,
                      const base::FilePath& app_data);

// Puts a marker back at `prior.path` as `prior` recorded it. A marker that
// did not exist is unlinked, except the Apps marker, which the Apps store
// cannot unlink: it is written `desktop`, which Desktop reads the same as a
// missing marker (apps_owner_replay.rs). Creates no folder but run/.

// Writes `contents` to the clean-quit marker the supervisor watches
// (runtime::DesktopQuitMarkerPath), creating its folder.
bool WriteQuitMarker(const base::FilePath& marker, std::string_view contents);

}  // namespace magican::desktop_retire

#endif  // CHROME_BROWSER_MAGICAN_DESKTOP_RETIRE_RETIRE_FILES_H_
