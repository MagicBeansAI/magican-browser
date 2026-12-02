// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_env_file.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <utility>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/memory/ptr_util.h"
#include "base/posix/eintr_wrapper.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/threading/scoped_blocking_call.h"

namespace magican::runtime {
namespace {

constexpr char kNoPrivateDirectory[] =
    "Could not create the private directory for the container's API keys";
constexpr char kNoEnvFile[] =
    "Could not write the private env-file for the container's API keys";

// The write of `contents` to the new env-file and its fsync.
bool WriteAndSync(int fd, std::string_view contents) {
  return base::WriteFileDescriptor(fd, contents) &&
         HANDLE_EINTR(fsync(fd)) == 0;
}

// A directory or file of this user that no group or other may use.
bool IsPrivate(int fd, bool directory) {
  struct stat info = {};
  if (fstat(fd, &info) != 0) {
    return false;
  }
  const bool kind_ok =
      directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode);
  return kind_ok && info.st_uid == geteuid() && (info.st_mode & 077) == 0;
}

// unlinkat that counts a name already gone as removed (X1 r2 I3: a missing
// file is not a failed unlink).
bool UnlinkAt(int dir, const char* name, int flags) {
  return unlinkat(dir, name, flags) == 0 || errno == ENOENT;
}

// Unlinks <dir_name>/env, then <dir_name>, under `run_dir`. True when
// nothing of this user's is left at that name: both removed or already
// gone, or what is there is not this user's directory (a symlink, a file or
// another user's entry, never followed or touched). False when an unlink
// failed, so the caller can try again.
bool RemoveUnder(int run_dir, const std::string& dir_name) {
  const int fd =
      HANDLE_EINTR(openat(run_dir, dir_name.c_str(),
                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  const int open_errno = errno;
  base::ScopedFD dir(fd);
  if (!dir.is_valid()) {
    if (open_errno == ENOENT || open_errno == ELOOP || open_errno == ENOTDIR) {
      return true;
    }
    // A directory that cannot be opened can still be removed when empty.
    return UnlinkAt(run_dir, dir_name.c_str(), AT_REMOVEDIR);
  }
  struct stat info = {};
  if (fstat(dir.get(), &info) != 0) {
    return false;
  }
  if (info.st_uid != geteuid()) {
    return true;
  }
  if (!UnlinkAt(dir.get(), kContainerEnvFileName, 0)) {
    return false;
  }
  dir.reset();
  return UnlinkAt(run_dir, dir_name.c_str(), AT_REMOVEDIR);
}

}  // namespace

// static
base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
ContainerEnvFile::Create(base::ScopedFD run_dir,
                         const base::FilePath& run_dir_path,
                         std::string_view contents,
                         base::OnceClosure on_removal_failure) {
  return CreateNamed(
      std::move(run_dir), run_dir_path,
      base::StrCat({kContainerEnvDirPrefix,
                    base::HexEncodeLower(base::RandBytesAsVector(16))}),
      contents, std::move(on_removal_failure), &WriteAndSync);
}

// static
base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
ContainerEnvFile::Create(base::ScopedFD run_dir,
                         const base::FilePath& run_dir_path,
                         std::string_view contents) {
  return Create(std::move(run_dir), run_dir_path, contents,
                base::OnceClosure());
}

// static
base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
ContainerEnvFile::CreateWithNameForTesting(base::ScopedFD run_dir,
                                           const base::FilePath& run_dir_path,
                                           const std::string& dir_name,
                                           std::string_view contents) {
  return CreateNamed(std::move(run_dir), run_dir_path, dir_name, contents,
                     base::OnceClosure(), &WriteAndSync);
}

// static
base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
ContainerEnvFile::CreateWithWriterForTesting(
    base::ScopedFD run_dir,
    const base::FilePath& run_dir_path,
    const std::string& dir_name,
    std::string_view contents,
    base::OnceClosure on_removal_failure,
    base::FunctionRef<bool(int, std::string_view)> write) {
  return CreateNamed(std::move(run_dir), run_dir_path, dir_name, contents,
                     std::move(on_removal_failure), write);
}

// static
base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
ContainerEnvFile::CreateNamed(
    base::ScopedFD run_dir,
    const base::FilePath& run_dir_path,
    const std::string& dir_name,
    std::string_view contents,
    base::OnceClosure on_removal_failure,
    base::FunctionRef<bool(int, std::string_view)> write) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!run_dir.is_valid() || run_dir_path.empty()) {
    return base::unexpected(kNoPrivateDirectory);
  }
  // mkdirat never follows a symlink at the last component and fails when
  // the name exists.
  if (HANDLE_EINTR(mkdirat(run_dir.get(), dir_name.c_str(), 0700)) != 0) {
    return base::unexpected(kNoPrivateDirectory);
  }
  base::ScopedFD dir(
      HANDLE_EINTR(openat(run_dir.get(), dir_name.c_str(),
                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  if (!dir.is_valid() || !IsPrivate(dir.get(), /*directory=*/true)) {
    dir.reset();
    // Empty, so it holds no key; still, the sweep takes it later when this
    // unlink fails.
    if (!UnlinkAt(run_dir.get(), dir_name.c_str(), AT_REMOVEDIR) &&
        on_removal_failure) {
      std::move(on_removal_failure).Run();
    }
    return base::unexpected(kNoPrivateDirectory);
  }
  const base::FilePath path =
      run_dir_path.Append(dir_name).Append(kContainerEnvFileName);
  // From here the object removes what was made, on every path, and asks for
  // the retry when its unlink fails: the closure is set before any byte is
  // written (X3 I3).
  std::unique_ptr<ContainerEnvFile> file = base::WrapUnique(
      new ContainerEnvFile(std::move(run_dir), std::move(dir), dir_name, path));
  file->SetOnRemovalFailure(std::move(on_removal_failure));
  base::ScopedFD out(HANDLE_EINTR(
      openat(file->dir_.get(), kContainerEnvFileName,
             O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)));
  // fchmod: the umask may only have narrowed 0600, but say it exactly.
  if (!out.is_valid() || fchmod(out.get(), 0600) != 0 ||
      !IsPrivate(out.get(), /*directory=*/false) ||
      !write(out.get(), contents)) {
    return base::unexpected(kNoEnvFile);
  }
  // Checked once more after the sync, before a replace may destroy the old
  // container on the strength of it (X1 r2 I2): still private, and holding
  // exactly what was written.
  struct stat written = {};
  if (fstat(out.get(), &written) != 0 ||
      !IsPrivate(out.get(), /*directory=*/false) || written.st_size < 0 ||
      static_cast<size_t>(written.st_size) != contents.size()) {
    return base::unexpected(kNoEnvFile);
  }
  return file;
}

ContainerEnvFile::ContainerEnvFile(base::ScopedFD run_dir,
                                   base::ScopedFD dir,
                                   std::string dir_name,
                                   base::FilePath path)
    : run_dir_(std::move(run_dir)),
      dir_(std::move(dir)),
      dir_name_(std::move(dir_name)),
      path_(std::move(path)) {}

ContainerEnvFile::~ContainerEnvFile() {
  Remove();
}

void ContainerEnvFile::SetOnRemovalFailure(base::OnceClosure retry) {
  on_removal_failure_ = std::move(retry);
}

bool ContainerEnvFile::Remove() {
  if (!run_dir_.is_valid()) {
    return true;
  }
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  bool file_gone = true;
  if (dir_.is_valid()) {
    file_gone = UnlinkAt(dir_.get(), kContainerEnvFileName, 0);
    if (file_gone) {
      dir_.reset();
    }
  }
  if (file_gone && UnlinkAt(run_dir_.get(), dir_name_.c_str(), AT_REMOVEDIR)) {
    run_dir_.reset();
    return true;
  }
  // Both fds stay, so a later Remove(), the destructor's at the latest,
  // tries again; the retry the owner set takes what is left after that.
  if (on_removal_failure_) {
    std::move(on_removal_failure_).Run();
  }
  return false;
}

bool RemoveStaleContainerEnvFiles(int run_dir,
                                  const base::FilePath& run_dir_path) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (run_dir < 0 || run_dir_path.empty()) {
    return true;
  }
  bool all_removed = true;
  // The names only: every removal goes through `run_dir` and refuses to
  // follow a symlink.
  base::FileEnumerator stale(run_dir_path, /*recursive=*/false,
                             base::FileEnumerator::DIRECTORIES,
                             base::StrCat({kContainerEnvDirPrefix, "*"}));
  for (base::FilePath entry = stale.Next(); !entry.empty();
       entry = stale.Next()) {
    if (!RemoveUnder(run_dir, entry.BaseName().value())) {
      all_removed = false;
    }
  }
  return all_removed;
}

}  // namespace magican::runtime
