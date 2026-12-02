// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_ENV_FILE_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_ENV_FILE_H_

#include <memory>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"

// The env-file that hands the container's API keys (container_api_keys.h)
// to `docker run --env-file` and `container run --env-file`, so no value is
// on argv (C1, 2 Dec 07:20). Its contents are never logged.
namespace magican::runtime {

// <run>/container-env.<32 hex>/env.
inline constexpr char kContainerEnvDirPrefix[] = "container-env.";
inline constexpr char kContainerEnvFileName[] = "env";

class ContainerEnvFile {
 public:
  // Makes a fresh directory under `run_dir` (OpenCheckedRunDirectory's fd
  // for `run_dir_path`) with mkdirat 0700, checks that it is a directory of
  // this user without group or other access, then creates `env` in it with
  // O_CREAT | O_EXCL | O_NOFOLLOW and mode 0600, writes `contents`, fsyncs
  // it, and checks again that it is private and exactly that long before
  // returning. On any failure what was made is unlinked and the error names
  // no content. Blocking.
  //
  // `on_removal_failure` (optional) is the SetOnRemovalFailure closure,
  // installed before the file is created (X3 I3): when a failed write, sync
  // or check is followed by a cleanup unlink that fails too, it runs before
  // Create returns, so the bytes already written are retried later.
  static base::expected<std::unique_ptr<ContainerEnvFile>, std::string> Create(
      base::ScopedFD run_dir,
      const base::FilePath& run_dir_path,
      std::string_view contents,
      base::OnceClosure on_removal_failure);
  static base::expected<std::unique_ptr<ContainerEnvFile>, std::string> Create(
      base::ScopedFD run_dir,
      const base::FilePath& run_dir_path,
      std::string_view contents);

  // Create with a fixed directory name instead of the random one, so a test
  // can put something at that name first: mkdirat then fails with EEXIST,
  // and what is there is left as it was.
  static base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
  CreateWithNameForTesting(base::ScopedFD run_dir,
                           const base::FilePath& run_dir_path,
                           const std::string& dir_name,
                           std::string_view contents);

  // Create with a fixed directory name and `write` in place of the write
  // and fsync of `contents` to the new file's fd, so a test can fail them
  // (and make the cleanup's unlink fail too).
  static base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
  CreateWithWriterForTesting(
      base::ScopedFD run_dir,
      const base::FilePath& run_dir_path,
      const std::string& dir_name,
      std::string_view contents,
      base::OnceClosure on_removal_failure,
      base::FunctionRef<bool(int, std::string_view)> write);

  ContainerEnvFile(const ContainerEnvFile&) = delete;
  ContainerEnvFile& operator=(const ContainerEnvFile&) = delete;
  // Remove().
  ~ContainerEnvFile();

  // For the CLI's --env-file.
  const base::FilePath& path() const { return path_; }

  // Run once, on the first Remove() that cannot unlink the file or its
  // directory (X1 r2 I3), to arrange a later retry. Optional.
  void SetOnRemovalFailure(base::OnceClosure retry);

  // Unlinks the file, then the directory, through the held directory fds.
  // A name already gone counts as removed. True once both are gone; later
  // calls then do nothing. On a failed unlink it keeps the fds, so a later
  // call (the destructor's at the latest) tries again, runs the
  // SetOnRemovalFailure closure the first time, and answers false.
  // Blocking.
  bool Remove();

 private:
  static base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
  CreateNamed(base::ScopedFD run_dir,
              const base::FilePath& run_dir_path,
              const std::string& dir_name,
              std::string_view contents,
              base::OnceClosure on_removal_failure,
              base::FunctionRef<bool(int, std::string_view)> write);

  ContainerEnvFile(base::ScopedFD run_dir,
                   base::ScopedFD dir,
                   std::string dir_name,
                   base::FilePath path);

  base::ScopedFD run_dir_;
  base::ScopedFD dir_;
  const std::string dir_name_;
  const base::FilePath path_;
  base::OnceClosure on_removal_failure_;
};

// Removes every container-env.* directory, and the env file in each, under
// `run_dir` (the fd for `run_dir_path`), whatever its age. Only for a caller
// that holds the runtime-lifecycle lease, so no create in flight in a live
// browser is touched (SweepStaleContainerEnvFiles, container_create.h).
// An entry that is not this user's directory is never followed or touched.
// False when an unlink of this user's entry failed, so the caller can retry;
// a name already gone counts as removed. Blocking.
bool RemoveStaleContainerEnvFiles(int run_dir,
                                  const base::FilePath& run_dir_path);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_ENV_FILE_H_
