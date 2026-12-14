// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/chromium_file_snapshot.h"

#include <tuple>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/strings/strcat.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/types/expected_macros.h"
#include "build/build_config.h"
#include "sql/database.h"
#include "sql/statement.h"

namespace {

inline constexpr sql::Database::Tag kDatabaseTag{"ChromiumImporter"};

// The subdirectory inside the browser-owned snapshot directory.
constexpr base::FilePath::CharType kTempDirPrefix[] =
    FILE_PATH_LITERAL("copy_");

// SQLite keeps uncommitted or un-checkpointed pages next to the database. A
// copy without them can lose recent rows or look corrupt.
constexpr std::string_view kSqliteCompanionSuffixes[] = {"-journal", "-wal"};

// How often a copy is retried when the source changed while it was copied.
constexpr int kMaxCopyAttempts = 3;

// What a source file looked like, to tell whether it changed during a copy.
struct FileState {
  bool exists = false;
  int64_t size = 0;
  base::Time last_modified;

  friend bool operator==(const FileState&, const FileState&) = default;
};

FileState GetFileState(const base::FilePath& path) {
  base::File::Info info;
  if (!base::GetFileInfo(path, &info)) {
    return FileState();
  }
  return {
      .exists = true, .size = info.size, .last_modified = info.last_modified};
}

// Copies `source` to `destination` if it exists and is at most `max_bytes`.
base::expected<void, ChromiumFileSnapshot::Error> CopyCapped(
    const base::FilePath& source,
    const base::FilePath& destination,
    int64_t max_bytes) {
  base::File file(source, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid()) {
    return base::unexpected(file.error_details() ==
                                    base::File::FILE_ERROR_NOT_FOUND
                                ? ChromiumFileSnapshot::Error::kMissing
                                : ChromiumFileSnapshot::Error::kUnreadable);
  }
  const int64_t size = file.GetLength();
  if (size < 0) {
    return base::unexpected(ChromiumFileSnapshot::Error::kUnreadable);
  }
  if (size > max_bytes) {
    return base::unexpected(ChromiumFileSnapshot::Error::kTooLarge);
  }
  if (!base::CopyFile(source, destination)) {
    return base::unexpected(ChromiumFileSnapshot::Error::kUnreadable);
  }
  return base::ok();
}

}  // namespace

ChromiumFileSnapshot::ChromiumFileSnapshot(const base::FilePath& profile_path)
    : profile_path_(profile_path) {}

ChromiumFileSnapshot::~ChromiumFileSnapshot() {
  if (temp_dir_.IsValid()) {
    base::ScopedBlockingCall scoped_blocking_call(
        FROM_HERE, base::BlockingType::MAY_BLOCK);
    std::ignore = temp_dir_.Delete();
  }
}

bool ChromiumFileSnapshot::Init(const base::FilePath& parent_dir) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  base::FilePath dir;
  if (parent_dir.empty() || !base::DirectoryExists(parent_dir) ||
      !base::CreateTemporaryDirInDir(parent_dir, kTempDirPrefix, &dir)) {
    return false;
  }
#if BUILDFLAG(IS_POSIX)
  // mkdtemp() already creates 0700; make the guarantee explicit, since the
  // directory will hold copies of encrypted password databases.
  if (!base::SetPosixFilePermissions(dir, base::FILE_PERMISSION_USER_MASK)) {
    std::ignore = base::DeletePathRecursively(dir);
    return false;
  }
#endif
  return temp_dir_.Set(dir);
}

base::expected<std::unique_ptr<sql::Database>, ChromiumFileSnapshot::Error>
ChromiumFileSnapshot::OpenSqliteCopy(std::string_view name,
                                     int64_t max_bytes,
                                     bool copy_shared_memory) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  CHECK(temp_dir_.IsValid());
  const base::FilePath copy = temp_dir_.GetPath().AppendASCII(name);

  // The database and its companions are copied one by one. If the source
  // browser commits, checkpoints or deletes its WAL meanwhile, the copies
  // don't belong together: an older but valid main file without the WAL
  // would pass quick_check and silently lack recent rows. So every file is
  // compared before and after; if anything changed, copy again, and after a
  // few tries report the item unreadable ("quit X and import again").
  std::vector<std::string> names = {std::string(name)};
  for (std::string_view suffix : kSqliteCompanionSuffixes) {
    names.push_back(base::StrCat({name, suffix}));
  }
  const std::string shared_memory_name = base::StrCat({name, "-shm"});
  if (copy_shared_memory) {
    names.push_back(shared_memory_name);
  }
  bool stable = false;
  for (int attempt = 0; attempt < kMaxCopyAttempts && !stable; ++attempt) {
    std::vector<FileState> before;
    for (const std::string& file : names) {
      before.push_back(GetFileState(profile_path_.AppendASCII(file)));
      std::ignore = base::DeleteFile(temp_dir_.GetPath().AppendASCII(file));
    }
    RETURN_IF_ERROR(
        CopyCapped(profile_path_.AppendASCII(name), copy, max_bytes));
    for (size_t i = 1; i < names.size(); ++i) {
      base::expected<void, Error> copied =
          CopyCapped(profile_path_.AppendASCII(names[i]),
                     temp_dir_.GetPath().AppendASCII(names[i]), max_bytes);
      if (!copied.has_value() && copied.error() != Error::kMissing) {
        return base::unexpected(copied.error());
      }
    }
    if (copy_hook_for_testing_) {
      copy_hook_for_testing_.Run(attempt);
    }
    stable = true;
    for (size_t i = 0; i < names.size(); ++i) {
      stable &= before[i] == GetFileState(profile_path_.AppendASCII(names[i]));
    }
  }
  if (!stable) {
    return base::unexpected(Error::kUnreadable);
  }

  // The copied WAL index is only used to check snapshot consistency. SQLite
  // rebuilds the index for the private copy before it opens the copied WAL.
  if (copy_shared_memory &&
      !base::DeleteFile(temp_dir_.GetPath().AppendASCII(shared_memory_name))) {
    return base::unexpected(Error::kUnreadable);
  }

  // The copy is private, so it is opened read-write: SQLite needs to roll back
  // a copied hot journal or fold a copied WAL into the database.
  auto db = std::make_unique<sql::Database>(kDatabaseTag);
  // Source files are untrusted: errors are expected and handled by the
  // caller, never fatal.
  db->set_error_callback(base::BindRepeating([](int, sql::Statement*) {}));
  if (!db->Open(copy)) {
    return base::unexpected(Error::kUnreadable);
  }
  sql::Statement check(db->GetUniqueStatement("PRAGMA quick_check"));
  if (!check.Step() || check.ColumnStringView(0) != "ok") {
    return base::unexpected(Error::kUnreadable);
  }
  return db;
}

base::expected<std::string, ChromiumFileSnapshot::Error>
ChromiumFileSnapshot::ReadSmallFile(std::string_view name, size_t max_bytes) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  const base::FilePath path = profile_path_.AppendASCII(name);
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid()) {
    return base::unexpected(file.error_details() ==
                                    base::File::FILE_ERROR_NOT_FOUND
                                ? Error::kMissing
                                : Error::kUnreadable);
  }
  const int64_t size = file.GetLength();
  if (size < 0) {
    return base::unexpected(Error::kUnreadable);
  }
  if (static_cast<uint64_t>(size) > max_bytes) {
    return base::unexpected(Error::kTooLarge);
  }
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(path, &contents, max_bytes)) {
    return base::unexpected(Error::kUnreadable);
  }
  return contents;
}
