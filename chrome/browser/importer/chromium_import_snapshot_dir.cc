// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_import_snapshot_dir.h"

#include <optional>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/ptr_util.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/synchronization/lock.h"
#include "base/task/thread_pool.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/common/importer/profile_import.mojom.h"

namespace {

constexpr base::FilePath::CharType kDirPrefix[] =
    FILE_PATH_LITERAL("magican_chromium_import_");
constexpr base::FilePath::CharType kLockFileName[] =
    FILE_PATH_LITERAL(".magican_import_lock");

// A directory without a lock file is one whose creation was interrupted;
// give a concurrent Create() in another process time to finish.
constexpr base::TimeDelta kUnlockedDirMinAge = base::Minutes(5);

// Directories this process created and still uses.
class LiveDirs {
 public:
  static LiveDirs& Get() {
    static base::NoDestructor<LiveDirs> instance;
    return *instance;
  }
  void Add(const base::FilePath& path) {
    base::AutoLock auto_lock(lock_);
    dirs_.insert(path);
  }
  void Remove(const base::FilePath& path) {
    base::AutoLock auto_lock(lock_);
    dirs_.erase(path);
  }
  bool Contains(const base::FilePath& path) {
    base::AutoLock auto_lock(lock_);
    return dirs_.contains(path);
  }

 private:
  base::Lock lock_;
  std::set<base::FilePath> dirs_;
};

base::FilePath TempRoot(const base::FilePath& temp_root) {
  if (!temp_root.empty()) {
    return temp_root;
  }
  base::FilePath system_temp;
  return base::GetTempDir(&system_temp) ? system_temp : base::FilePath();
}

// Mirrors use the same 64 MiB bound as the utility bookmark reader.
constexpr size_t kMaxWorkspaceBookmarkBytes = 64 * 1024 * 1024;

bool ReadWorkspaceBookmarkFile(const base::FilePath& path,
                               std::optional<std::string>& result) {
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid()) {
    return file.error_details() == base::File::FILE_ERROR_NOT_FOUND;
  }
  const int64_t size = file.GetLength();
  if (size < 0 || static_cast<uint64_t>(size) > kMaxWorkspaceBookmarkBytes) {
    return false;
  }
  result.emplace();
  return base::ReadFileToStringWithMaxSize(path, &*result,
                                           kMaxWorkspaceBookmarkBytes);
}

}  // namespace

// static
std::unique_ptr<ChromiumImportSnapshotDir> ChromiumImportSnapshotDir::Create(
    const base::FilePath& temp_root) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  const base::FilePath root = TempRoot(temp_root);
  base::FilePath dir;
  if (root.empty() || !base::CreateTemporaryDirInDir(root, kDirPrefix, &dir)) {
    return nullptr;
  }
#if BUILDFLAG(IS_POSIX)
  // mkdtemp() already creates 0700; make the guarantee explicit, since the
  // directory will hold copies of encrypted password databases.
  if (!base::SetPosixFilePermissions(dir, base::FILE_PERMISSION_USER_MASK)) {
    std::ignore = base::DeletePathRecursively(dir);
    return nullptr;
  }
#endif
  base::File lock_file(dir.Append(kLockFileName), base::File::FLAG_CREATE |
                                                      base::File::FLAG_READ |
                                                      base::File::FLAG_WRITE);
  if (!lock_file.IsValid() ||
      lock_file.Lock(base::File::LockMode::kExclusive) != base::File::FILE_OK) {
    std::ignore = base::DeletePathRecursively(dir);
    return nullptr;
  }
  LiveDirs::Get().Add(dir);
  return base::WrapUnique(
      new ChromiumImportSnapshotDir(dir, std::move(lock_file)));
}

ChromiumImportSnapshotDir::ChromiumImportSnapshotDir(base::FilePath path,
                                                     base::File lock_file)
    : path_(std::move(path)), lock_file_(std::move(lock_file)) {}

ChromiumImportSnapshotDir::~ChromiumImportSnapshotDir() {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  std::ignore = base::DeletePathRecursively(path_);
  lock_file_.Close();
  LiveDirs::Get().Remove(path_);
}

// static
int ChromiumImportSnapshotDir::SweepStale(const base::FilePath& temp_root) {
  base::ScopedBlockingCall scoped_blocking_call(FROM_HERE,
                                                base::BlockingType::MAY_BLOCK);
  const base::FilePath root = TempRoot(temp_root);
  if (root.empty()) {
    return 0;
  }
  int deleted = 0;
  base::FileEnumerator enumerator(
      root, /*recursive=*/false, base::FileEnumerator::DIRECTORIES,
      base::FilePath::StringType(kDirPrefix) + FILE_PATH_LITERAL("*"));
  for (base::FilePath dir = enumerator.Next(); !dir.empty();
       dir = enumerator.Next()) {
    // Ours and in use. Checked first: opening and closing the lock file here
    // would drop this process's own fcntl lock.
    if (LiveDirs::Get().Contains(dir)) {
      continue;
    }
    base::File lock_file(dir.Append(kLockFileName), base::File::FLAG_OPEN |
                                                        base::File::FLAG_READ |
                                                        base::File::FLAG_WRITE);
    if (lock_file.IsValid()) {
      if (lock_file.Lock(base::File::LockMode::kExclusive) !=
          base::File::FILE_OK) {
        continue;  // Another Magican process is importing into it.
      }
      std::ignore = lock_file.Unlock();
      lock_file.Close();
    } else if (base::Time::Now() - enumerator.GetInfo().GetLastModifiedTime() <
               kUnlockedDirMinAge) {
      continue;
    }
    if (base::DeletePathRecursively(dir)) {
      ++deleted;
    }
  }
  return deleted;
}

namespace importer {

chrome::mojom::VerifiedWorkspaceBookmarksPtr ReadVerifiedWorkspaceBookmarks(
    const base::FilePath& source_dir,
    base::FunctionRef<bool(const std::string&, std::string*)> decrypt) {
  if (!base::DirectoryExists(source_dir)) {
    return nullptr;
  }

  auto snapshot = chrome::mojom::VerifiedWorkspaceBookmarks::New();
  for (std::string_view name : {"Bookmarks", "AccountBookmarks"}) {
    std::optional<std::string> verified;
    if (!ReadWorkspaceBookmarkFile(source_dir.AppendASCII(name), verified)) {
      return nullptr;
    }
    for (std::string_view suffix : {"", "2"}) {
      std::optional<std::string> encrypted;
      const auto filename = base::StrCat({"Encrypted", name, suffix});
      if (!ReadWorkspaceBookmarkFile(source_dir.AppendASCII(filename),
                                     encrypted)) {
        return nullptr;
      }
      if (!encrypted) {
        continue;
      }
      std::string decrypted;
      if (!decrypt(*encrypted, &decrypted) ||
          decrypted.size() > kMaxWorkspaceBookmarkBytes ||
          (verified && decrypted != *verified)) {
        return nullptr;
      }
      if (!verified) {
        verified = std::move(decrypted);
      }
    }
    if (verified) {
      // A present empty file is malformed. Reserve the empty wire value for
      // a store that was absent at the verified read.
      if (verified->empty()) {
        return nullptr;
      }
      auto& buffer = name == "Bookmarks" ? snapshot->local : snapshot->account;
      buffer = mojo_base::BigBuffer(base::as_byte_span(*verified));
    }
  }
  return snapshot;
}

void ScheduleChromiumImportSnapshotSweep() {
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(
          [] { ChromiumImportSnapshotDir::SweepStale(base::FilePath()); }));
}

}  // namespace importer
