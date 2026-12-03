// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_UTILITY_IMPORTER_CHROMIUM_FILE_SNAPSHOT_H_
#define CHROME_UTILITY_IMPORTER_CHROMIUM_FILE_SNAPSHOT_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "base/types/expected.h"

namespace sql {
class Database;
}  // namespace sql

// Reads a Chromium-family profile without touching its live files.
//
// A running browser holds `History` and `Login Data` with an exclusive SQLite
// lock, and may write any file at any time. SQLite files are therefore copied
// (with their `-journal` and `-wal` companions) into a private 0700 temporary
// directory and only the copy is opened. A copy that fails
// `PRAGMA quick_check` is reported as unreadable, and the live file is never
// tried instead. JSON files, which Chromium replaces atomically, are read
// directly with a size cap.
//
// The temporary directory, which holds ciphertext when `Login Data` is
// copied, is deleted when the snapshot is destroyed. Copies left behind by a
// crash are removed by SweepStale() at the start of the next import.
class ChromiumFileSnapshot {
 public:
  enum class Error {
    // The file does not exist in the source profile.
    kMissing,
    // The file is larger than the caller's cap.
    kTooLarge,
    // The file could not be copied, opened or read, or the copy failed
    // `PRAGMA quick_check`. Usually the source browser is busy writing it.
    kUnreadable,
  };

  explicit ChromiumFileSnapshot(const base::FilePath& profile_path);
  ChromiumFileSnapshot(const ChromiumFileSnapshot&) = delete;
  ChromiumFileSnapshot& operator=(const ChromiumFileSnapshot&) = delete;
  ~ChromiumFileSnapshot();

  // Creates the private temporary directory under `temp_root` (the system
  // temporary directory when empty). Must succeed before any Open* call.
  bool Init(const base::FilePath& temp_root = base::FilePath());

  // Copies the SQLite file `name` and its journal files, then opens the copy
  // and runs `PRAGMA quick_check` on it.
  base::expected<std::unique_ptr<sql::Database>, Error> OpenSqliteCopy(
      std::string_view name,
      int64_t max_bytes);

  // Reads the small file `name` straight from the source profile.
  base::expected<std::string, Error> ReadSmallFile(std::string_view name,
                                                   size_t max_bytes);

  // Deletes snapshot directories under `temp_root` (the system temporary
  // directory when empty) that are older than `min_age`. Returns how many were
  // deleted.
  static int SweepStale(base::TimeDelta min_age,
                        const base::FilePath& temp_root = base::FilePath());

  const base::FilePath& temp_dir_for_testing() const {
    return temp_dir_.GetPath();
  }

 private:
  const base::FilePath profile_path_;
  base::ScopedTempDir temp_dir_;
};

#endif  // CHROME_UTILITY_IMPORTER_CHROMIUM_FILE_SNAPSHOT_H_
