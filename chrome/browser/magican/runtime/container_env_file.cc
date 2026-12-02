// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_env_file.h"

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

// Unlinks <dir_name>/env, then <dir_name>, under `run_dir`, when the
// directory was last modified before `modified_before`.
void RemoveUnder(int run_dir,
                 const std::string& dir_name,
                 base::Time modified_before) {
  base::ScopedFD dir(
      HANDLE_EINTR(openat(run_dir, dir_name.c_str(),
                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  if (dir.is_valid()) {
    struct stat info = {};
    if (fstat(dir.get(), &info) != 0 || info.st_uid != geteuid()) {
      return;
    }
    // Creating `env` modifies the directory, so its time is the create's.
    if (base::Time::FromTimeT(info.st_mtime) >= modified_before) {
      return;
    }
    unlinkat(dir.get(), kContainerEnvFileName, 0);
    dir.reset();
  } else if (!modified_before.is_max()) {
    // Its age is unknown, so it may be a create's in flight.
    return;
  }
  unlinkat(run_dir, dir_name.c_str(), AT_REMOVEDIR);
}

}  // namespace

// static
base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
ContainerEnvFile::Create(base::ScopedFD run_dir,
                         const base::FilePath& run_dir_path,
                         std::string_view contents) {
  return CreateNamed(
      std::move(run_dir), run_dir_path,
      base::StrCat({kContainerEnvDirPrefix,
                    base::HexEncodeLower(base::RandBytesAsVector(16))}),
      contents);
}

// static
base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
ContainerEnvFile::CreateWithNameForTesting(base::ScopedFD run_dir,
                                           const base::FilePath& run_dir_path,
                                           const std::string& dir_name,
                                           std::string_view contents) {
  return CreateNamed(std::move(run_dir), run_dir_path, dir_name, contents);
}

// static
base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
ContainerEnvFile::CreateNamed(base::ScopedFD run_dir,
                              const base::FilePath& run_dir_path,
                              const std::string& dir_name,
                              std::string_view contents) {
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
    unlinkat(run_dir.get(), dir_name.c_str(), AT_REMOVEDIR);
    return base::unexpected(kNoPrivateDirectory);
  }
  const base::FilePath path =
      run_dir_path.Append(dir_name).Append(kContainerEnvFileName);
  // From here the object removes what was made, on every path.
  std::unique_ptr<ContainerEnvFile> file = base::WrapUnique(
      new ContainerEnvFile(std::move(run_dir), std::move(dir), dir_name, path));
  base::ScopedFD out(HANDLE_EINTR(
      openat(file->dir_.get(), kContainerEnvFileName,
             O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)));
  // fchmod: the umask may only have narrowed 0600, but say it exactly.
  if (!out.is_valid() || fchmod(out.get(), 0600) != 0 ||
      !IsPrivate(out.get(), /*directory=*/false) ||
      !base::WriteFileDescriptor(out.get(), contents) ||
      HANDLE_EINTR(fsync(out.get())) != 0) {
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

void ContainerEnvFile::Remove() {
  if (!run_dir_.is_valid()) {
    return;
  }
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (dir_.is_valid()) {
    unlinkat(dir_.get(), kContainerEnvFileName, 0);
    dir_.reset();
  }
  unlinkat(run_dir_.get(), dir_name_.c_str(), AT_REMOVEDIR);
  run_dir_.reset();
}

void RemoveStaleContainerEnvFiles(int run_dir,
                                  const base::FilePath& run_dir_path,
                                  base::Time modified_before) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (run_dir < 0 || run_dir_path.empty()) {
    return;
  }
  // The names only: every removal goes through `run_dir` and refuses to
  // follow a symlink.
  base::FileEnumerator stale(run_dir_path, /*recursive=*/false,
                             base::FileEnumerator::DIRECTORIES,
                             base::StrCat({kContainerEnvDirPrefix, "*"}));
  for (base::FilePath entry = stale.Next(); !entry.empty();
       entry = stale.Next()) {
    RemoveUnder(run_dir, entry.BaseName().value(), modified_before);
  }
}

}  // namespace magican::runtime
