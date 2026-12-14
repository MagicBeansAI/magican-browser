// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_IMPORTER_CHROMIUM_IMPORT_SNAPSHOT_DIR_H_
#define CHROME_BROWSER_IMPORTER_CHROMIUM_IMPORT_SNAPSHOT_DIR_H_

#include <memory>
#include <string>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/functional/function_ref.h"

// The private directory a Chromium-family import copies source files into
// (whole History, Web Data and Login Data copies). The browser process owns
// it, not the import process (design sections 0 and 7):
//
// - The browser creates it (0700, in the per-user temporary directory) before
//   launching the import process and passes the path in SourceProfile.
// - The browser deletes it when the import host goes away: normal end,
//   cancel, or the import process dying.
// - What a crash of the browser itself leaves behind is swept at the next
//   browser start, and whenever an import host goes away.
//
// A live directory holds an fcntl lock on its lock file, so a sweep from
// another Magican process (another user data directory) leaves it alone;
// directories of this process are skipped through an in-process registry,
// since fcntl locks don't exclude the process that holds them.
//
// All methods block: call them on a MayBlock sequence.
class ChromiumImportSnapshotDir {
 public:
  // Creates a directory under `temp_root` (the system temporary directory
  // when empty). Returns null on failure.
  static std::unique_ptr<ChromiumImportSnapshotDir> Create(
      const base::FilePath& temp_root = base::FilePath());

  // Deletes snapshot directories under `temp_root` (the system temporary
  // directory when empty) that no live import uses. Returns how many.
  static int SweepStale(const base::FilePath& temp_root = base::FilePath());

  ChromiumImportSnapshotDir(const ChromiumImportSnapshotDir&) = delete;
  ChromiumImportSnapshotDir& operator=(const ChromiumImportSnapshotDir&) =
      delete;
  // Deletes the directory and everything in it.
  ~ChromiumImportSnapshotDir();

  const base::FilePath& path() const { return path_; }

 private:
  ChromiumImportSnapshotDir(base::FilePath path, base::File lock_file);

  const base::FilePath path_;
  base::File lock_file_;
};

namespace importer {

// Stages each cleartext bookmark store only once its encrypted counterparts
// are proven identical. The utility reads only the staged copies. An encrypted
// file without a matching cleartext store is left in the original profile.
bool StageVerifiedWorkspaceBookmarks(
    const base::FilePath& source_dir,
    const base::FilePath& snapshot_dir,
    base::FunctionRef<bool(const std::string&, std::string*)> decrypt);

// Posts a best-effort sweep of leftover snapshot directories. Called once at
// browser start.
void ScheduleChromiumImportSnapshotSweep();

}  // namespace importer

#endif  // CHROME_BROWSER_IMPORTER_CHROMIUM_IMPORT_SNAPSHOT_DIR_H_
