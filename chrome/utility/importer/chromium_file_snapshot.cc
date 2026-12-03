// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/chromium_file_snapshot.h"

#include <tuple>
#include <utility>

#include "base/check.h"
#include "base/files/file_enumerator.h"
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

// Snapshot directories are named with this prefix, so SweepStale() can find
// them.
constexpr base::FilePath::CharType kTempDirPrefix[] =
    FILE_PATH_LITERAL("magican_chromium_import_");

// SQLite keeps uncommitted or un-checkpointed pages next to the database. A
// copy without them can lose recent rows or look corrupt.
constexpr std::string_view kSqliteCompanionSuffixes[] = {"-journal", "-wal"};

base::FilePath GetTempRoot(const base::FilePath& temp_root) {
  if (!temp_root.empty()) {
    return temp_root;
  }
  base::FilePath system_temp;
  if (!base::GetTempDir(&system_temp)) {
    return base::FilePath();
  }
  return system_temp;
}

// Copies `source` to `destination` if it exists and is at most `max_bytes`.
base::expected<void, ChromiumFileSnapshot::Error> CopyCapped(
    const base::FilePath& source,
    const base::FilePath& destination,
    int64_t max_bytes) {
  if (!base::PathExists(source)) {
    return base::unexpected(ChromiumFileSnapshot::Error::kMissing);
  }
  std::optional<int64_t> size = base::GetFileSize(source);
  if (!size) {
    return base::unexpected(ChromiumFileSnapshot::Error::kUnreadable);
  }
  if (*size > max_bytes) {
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

bool ChromiumFileSnapshot::Init(const base::FilePath& temp_root) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  const base::FilePath root = GetTempRoot(temp_root);
  base::FilePath dir;
  if (root.empty() ||
      !base::CreateTemporaryDirInDir(root, kTempDirPrefix, &dir)) {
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
ChromiumFileSnapshot::OpenSqliteCopy(std::string_view name, int64_t max_bytes) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  CHECK(temp_dir_.IsValid());
  const base::FilePath source = profile_path_.AppendASCII(name);
  const base::FilePath copy = temp_dir_.GetPath().AppendASCII(name);
  RETURN_IF_ERROR(CopyCapped(source, copy, max_bytes));
  for (std::string_view suffix : kSqliteCompanionSuffixes) {
    const std::string companion = base::StrCat({name, suffix});
    base::expected<void, Error> copied =
        CopyCapped(profile_path_.AppendASCII(companion),
                   temp_dir_.GetPath().AppendASCII(companion), max_bytes);
    if (!copied.has_value() && copied.error() != Error::kMissing) {
      return base::unexpected(copied.error());
    }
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
  if (!base::PathExists(path)) {
    return base::unexpected(Error::kMissing);
  }
  std::optional<int64_t> size = base::GetFileSize(path);
  if (!size) {
    return base::unexpected(Error::kUnreadable);
  }
  if (*size < 0 || static_cast<uint64_t>(*size) > max_bytes) {
    return base::unexpected(Error::kTooLarge);
  }
  std::string contents;
  if (!base::ReadFileToStringWithMaxSize(path, &contents, max_bytes)) {
    return base::unexpected(Error::kUnreadable);
  }
  return contents;
}

// static
int ChromiumFileSnapshot::SweepStale(base::TimeDelta min_age,
                                     const base::FilePath& temp_root) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  const base::FilePath root = GetTempRoot(temp_root);
  if (root.empty()) {
    return 0;
  }
  const base::Time cutoff = base::Time::Now() - min_age;
  int deleted = 0;
  base::FileEnumerator enumerator(
      root, /*recursive=*/false, base::FileEnumerator::DIRECTORIES,
      base::FilePath::StringType(kTempDirPrefix) + FILE_PATH_LITERAL("*"));
  for (base::FilePath path = enumerator.Next(); !path.empty();
       path = enumerator.Next()) {
    if (enumerator.GetInfo().GetLastModifiedTime() < cutoff &&
        base::DeletePathRecursively(path)) {
      ++deleted;
    }
  }
  return deleted;
}
