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
#include "base/time/time.h"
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
  // returning. On any failure nothing is left behind and the error names no
  // content. Blocking.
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

  ContainerEnvFile(const ContainerEnvFile&) = delete;
  ContainerEnvFile& operator=(const ContainerEnvFile&) = delete;
  // Remove().
  ~ContainerEnvFile();

  // For the CLI's --env-file.
  const base::FilePath& path() const { return path_; }

  // Unlinks the file, then the directory, through the held directory fds.
  // Runs once; later calls do nothing. Blocking.
  void Remove();

 private:
  static base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
  CreateNamed(base::ScopedFD run_dir,
              const base::FilePath& run_dir_path,
              const std::string& dir_name,
              std::string_view contents);

  ContainerEnvFile(base::ScopedFD run_dir,
                   base::ScopedFD dir,
                   std::string dir_name,
                   base::FilePath path);

  base::ScopedFD run_dir_;
  base::ScopedFD dir_;
  const std::string dir_name_;
  const base::FilePath path_;
};

// Removes the container-env.* directories, and the env file in each, that a
// browser which stopped during a create left under `run_dir` (the fd for
// `run_dir_path`). Run under the runtime-lifecycle lease before a new one is
// made, so no create in flight in a live browser is touched. Only a
// directory last modified before `modified_before` is removed:
// base::Time::Max() for all of them, or a cutoff for the startup sweep,
// which spares a dead browser's `run` that may still be fetching the image
// (self r2 n1). Blocking.
void RemoveStaleContainerEnvFiles(int run_dir,
                                  const base::FilePath& run_dir_path,
                                  base::Time modified_before);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_ENV_FILE_H_
