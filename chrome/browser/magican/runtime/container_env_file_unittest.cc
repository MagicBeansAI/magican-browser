// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_env_file.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/posix/eintr_wrapper.h"
#include "base/test/bind.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/container_env_file_test_access.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

constexpr char kContents[] = "OPENAI_API_KEY=sk-test\n";

base::ScopedFD OpenDir(const base::FilePath& dir) {
  return base::ScopedFD(HANDLE_EINTR(
      open(dir.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
}

int ModeOf(const base::FilePath& path) {
  struct stat info = {};
  if (lstat(path.value().c_str(), &info) != 0) {
    return -1;
  }
  return static_cast<int>(info.st_mode & 07777);
}

TEST(MagicanContainerEnvFile, WritesAPrivateFileAndRemovesItAll) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  base::expected<std::unique_ptr<ContainerEnvFile>, std::string> file =
      ContainerEnvFile::Create(OpenDir(run.GetPath()), run.GetPath(),
                               kContents);
  ASSERT_TRUE(file.has_value());
  const base::FilePath path = (*file)->path();
  const base::FilePath dir = path.DirName();
  EXPECT_EQ(dir.DirName(), run.GetPath());
  EXPECT_TRUE(dir.BaseName().value().starts_with(kContainerEnvDirPrefix));
  EXPECT_EQ(dir.BaseName().value().size(),
            std::string(kContainerEnvDirPrefix).size() + 32);
  EXPECT_EQ(path.BaseName().value(), kContainerEnvFileName);
  EXPECT_EQ(ModeOf(dir), 0700);
  EXPECT_EQ(ModeOf(path), 0600);
  std::string read;
  ASSERT_TRUE(base::ReadFileToString(path, &read));
  EXPECT_EQ(read, kContents);

  (*file)->Remove();
  EXPECT_FALSE(base::PathExists(path));
  EXPECT_FALSE(base::PathExists(dir));
  // Once only.
  (*file)->Remove();
  EXPECT_TRUE(base::IsDirectoryEmpty(run.GetPath()));
}

TEST(MagicanContainerEnvFile, TheDestructorRemovesIt) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  base::FilePath path;
  {
    base::expected<std::unique_ptr<ContainerEnvFile>, std::string> file =
        ContainerEnvFile::Create(OpenDir(run.GetPath()), run.GetPath(),
                                 kContents);
    ASSERT_TRUE(file.has_value());
    path = (*file)->path();
    EXPECT_TRUE(base::PathExists(path));
  }
  EXPECT_FALSE(base::PathExists(path));
  EXPECT_TRUE(base::IsDirectoryEmpty(run.GetPath()));
}

TEST(MagicanContainerEnvFile, EachCreateGetsItsOwnDirectory) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  auto first = ContainerEnvFile::Create(OpenDir(run.GetPath()), run.GetPath(),
                                        kContents);
  auto second = ContainerEnvFile::Create(OpenDir(run.GetPath()), run.GetPath(),
                                         kContents);
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());
  EXPECT_NE((*first)->path(), (*second)->path());
}

TEST(MagicanContainerEnvFile, RefusesWithoutARunDirectory) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  const auto file =
      ContainerEnvFile::Create(base::ScopedFD(), run.GetPath(), kContents);
  ASSERT_FALSE(file.has_value());
  EXPECT_EQ(file.error().find("sk-test"), std::string::npos);
  EXPECT_TRUE(base::IsDirectoryEmpty(run.GetPath()));
}

// Self r1 m10: the name is never reused. Whatever is already at it, a
// directory holding an env file, a regular file or a symlink, makes the
// create fail, and is left exactly as it was.
TEST(MagicanContainerEnvFile, NeverReusesOrFollowsAnExistingName) {
  base::ScopedTempDir run;
  base::ScopedTempDir elsewhere;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  ASSERT_TRUE(elsewhere.CreateUniqueTempDir());
  const std::string taken_dir = std::string(kContainerEnvDirPrefix) + "dir";
  ASSERT_TRUE(base::CreateDirectory(run.GetPath().Append(taken_dir)));
  const base::FilePath taken_env =
      run.GetPath().Append(taken_dir).Append(kContainerEnvFileName);
  ASSERT_TRUE(base::WriteFile(taken_env, "keep"));
  const std::string taken_file = std::string(kContainerEnvDirPrefix) + "file";
  ASSERT_TRUE(base::WriteFile(run.GetPath().Append(taken_file), "keep"));
  const std::string taken_link = std::string(kContainerEnvDirPrefix) + "link";
  ASSERT_TRUE(base::CreateSymbolicLink(elsewhere.GetPath(),
                                       run.GetPath().Append(taken_link)));

  for (const std::string& name : {taken_dir, taken_file, taken_link}) {
    const auto file = ContainerEnvFile::CreateWithNameForTesting(
        OpenDir(run.GetPath()), run.GetPath(), name, kContents);
    ASSERT_FALSE(file.has_value()) << name;
    EXPECT_EQ(file.error().find("sk-test"), std::string::npos);
  }
  std::string read;
  ASSERT_TRUE(base::ReadFileToString(taken_env, &read));
  EXPECT_EQ(read, "keep");
  ASSERT_TRUE(base::ReadFileToString(run.GetPath().Append(taken_file), &read));
  EXPECT_EQ(read, "keep");
  EXPECT_TRUE(base::IsLink(run.GetPath().Append(taken_link)));
  EXPECT_TRUE(base::IsDirectoryEmpty(elsewhere.GetPath()));
}

TEST(MagicanContainerEnvFile, RemovesWhatAStoppedBrowserLeft) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  const base::FilePath stale =
      run.GetPath().Append(std::string(kContainerEnvDirPrefix) + "dead");
  ASSERT_TRUE(base::CreateDirectory(stale));
  ASSERT_TRUE(base::WriteFile(stale.Append(kContainerEnvFileName), kContents));
  const base::FilePath empty_stale =
      run.GetPath().Append(std::string(kContainerEnvDirPrefix) + "empty");
  ASSERT_TRUE(base::CreateDirectory(empty_stale));
  const base::FilePath other = run.GetPath().Append("host-relay.lock");
  ASSERT_TRUE(base::WriteFile(other, ""));
  const base::FilePath other_dir = run.GetPath().Append("keep");
  ASSERT_TRUE(base::CreateDirectory(other_dir));

  const base::ScopedFD fd = OpenDir(run.GetPath());
  EXPECT_TRUE(RemoveStaleContainerEnvFiles(fd.get(), run.GetPath()));
  EXPECT_FALSE(base::PathExists(stale));
  EXPECT_FALSE(base::PathExists(empty_stale));
  EXPECT_TRUE(base::PathExists(other));
  EXPECT_TRUE(base::PathExists(other_dir));
}

TEST(MagicanContainerEnvFile, StaleRemovalNeverFollowsASymlink) {
  base::ScopedTempDir run;
  base::ScopedTempDir elsewhere;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  ASSERT_TRUE(elsewhere.CreateUniqueTempDir());
  const base::FilePath target =
      elsewhere.GetPath().Append(kContainerEnvFileName);
  ASSERT_TRUE(base::WriteFile(target, "keep"));
  ASSERT_TRUE(base::CreateSymbolicLink(
      elsewhere.GetPath(),
      run.GetPath().Append(std::string(kContainerEnvDirPrefix) + "link")));
  const base::ScopedFD fd = OpenDir(run.GetPath());
  // Not this user's directory, so nothing to retry either.
  EXPECT_TRUE(RemoveStaleContainerEnvFiles(fd.get(), run.GetPath()));
  EXPECT_TRUE(base::PathExists(target));
}

// X1 r2 I3: under the lease every leftover goes, however young.
TEST(MagicanContainerEnvFile, StaleRemovalTakesEveryAge) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  const base::FilePath old_dir =
      run.GetPath().Append(std::string(kContainerEnvDirPrefix) + "old");
  const base::FilePath young_dir =
      run.GetPath().Append(std::string(kContainerEnvDirPrefix) + "young");
  for (const base::FilePath& dir : {old_dir, young_dir}) {
    ASSERT_TRUE(base::CreateDirectory(dir));
    ASSERT_TRUE(base::WriteFile(dir.Append(kContainerEnvFileName), kContents));
  }
  const base::Time an_hour_ago = base::Time::Now() - base::Hours(1);
  ASSERT_TRUE(base::TouchFile(old_dir, an_hour_ago, an_hour_ago));
  const base::ScopedFD fd = OpenDir(run.GetPath());
  EXPECT_TRUE(RemoveStaleContainerEnvFiles(fd.get(), run.GetPath()));
  EXPECT_TRUE(base::IsDirectoryEmpty(run.GetPath()));
}

// X1 r2 I3: an entry that cannot be unlinked is reported, so the caller can
// retry, and goes once it can be.
TEST(MagicanContainerEnvFile, StaleRemovalReportsAFailedUnlink) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  const base::FilePath stuck =
      run.GetPath().Append(std::string(kContainerEnvDirPrefix) + "stuck");
  // unlink() refuses a directory, so an `env` that is one cannot go.
  ASSERT_TRUE(base::CreateDirectory(stuck.Append(kContainerEnvFileName)));
  const base::ScopedFD fd = OpenDir(run.GetPath());
  EXPECT_FALSE(RemoveStaleContainerEnvFiles(fd.get(), run.GetPath()));
  EXPECT_TRUE(base::PathExists(stuck));
  ASSERT_TRUE(base::DeleteFile(stuck.Append(kContainerEnvFileName)));
  EXPECT_TRUE(RemoveStaleContainerEnvFiles(fd.get(), run.GetPath()));
  EXPECT_FALSE(base::PathExists(stuck));
}

// X1 r2 I3: a file someone else already removed is not a failure.
TEST(MagicanContainerEnvFile, AFileAlreadyGoneCountsAsRemoved) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  auto file = ContainerEnvFile::Create(OpenDir(run.GetPath()), run.GetPath(),
                                       kContents);
  ASSERT_TRUE(file.has_value());
  int retries = 0;
  (*file)->SetOnRemovalFailure(
      base::BindLambdaForTesting([&retries] { ++retries; }));
  ASSERT_TRUE(base::DeleteFile((*file)->path()));
  EXPECT_TRUE((*file)->Remove());
  EXPECT_EQ(retries, 0);
  EXPECT_TRUE(base::IsDirectoryEmpty(run.GetPath()));
}

// X1 r2 I3: a failed unlink keeps the fds for the next try and asks the
// owner for its retry, once.
TEST(MagicanContainerEnvFile, AFailedRemovalIsKeptAndReported) {
  if (geteuid() == 0) {
    GTEST_SKIP() << "root ignores directory permissions";
  }
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  auto file = ContainerEnvFile::Create(OpenDir(run.GetPath()), run.GetPath(),
                                       kContents);
  ASSERT_TRUE(file.has_value());
  int retries = 0;
  (*file)->SetOnRemovalFailure(
      base::BindLambdaForTesting([&retries] { ++retries; }));
  const base::FilePath path = (*file)->path();
  const base::FilePath dir = path.DirName();
  ASSERT_TRUE(base::SetPosixFilePermissions(dir, 0500));
  EXPECT_FALSE((*file)->Remove());
  EXPECT_FALSE((*file)->Remove());
  EXPECT_EQ(retries, 1);
  EXPECT_TRUE(base::PathExists(path));
  ASSERT_TRUE(base::SetPosixFilePermissions(dir, 0700));
  EXPECT_TRUE((*file)->Remove());
  EXPECT_FALSE(base::PathExists(dir));
  EXPECT_EQ(retries, 1);
}

// X3 I3: a write or sync that fails after bytes reached the file is cleaned
// up by Create. When that unlink fails too, the retry set before the file
// existed runs, once, so the leftover is swept later.
TEST(MagicanContainerEnvFile, AFailedWriteWhoseCleanupFailsAsksForARetry) {
  if (geteuid() == 0) {
    GTEST_SKIP() << "root ignores directory permissions";
  }
  // Some bytes then a failed write; all bytes then a failed sync.
  for (const size_t written : {size_t{4}, std::string_view(kContents).size()}) {
    base::ScopedTempDir run;
    ASSERT_TRUE(run.CreateUniqueTempDir());
    const std::string name = std::string(kContainerEnvDirPrefix) + "failed";
    const base::FilePath dir = run.GetPath().Append(name);
    int retries = 0;
    const auto file = ContainerEnvFileTestAccess::CreateWithWriter(
        OpenDir(run.GetPath()), run.GetPath(), name, kContents,
        base::BindLambdaForTesting([&retries] { ++retries; }),
        [&](int fd, std::string_view contents) {
          EXPECT_TRUE(
              base::WriteFileDescriptor(fd, contents.substr(0, written)));
          // The folder can no longer change, so the cleanup's unlink fails.
          EXPECT_TRUE(base::SetPosixFilePermissions(dir, 0500));
          return false;
        });
    ASSERT_FALSE(file.has_value());
    EXPECT_EQ(file.error().find("sk-test"), std::string::npos);
    EXPECT_EQ(retries, 1);
    EXPECT_TRUE(base::PathExists(dir.Append(kContainerEnvFileName)));
    // The sweep the retry stands for takes it once the folder can change.
    ASSERT_TRUE(base::SetPosixFilePermissions(dir, 0700));
    const base::ScopedFD fd = OpenDir(run.GetPath());
    EXPECT_TRUE(RemoveStaleContainerEnvFiles(fd.get(), run.GetPath()));
    EXPECT_TRUE(base::IsDirectoryEmpty(run.GetPath()));
  }
}

// A failed write whose cleanup works leaves nothing and asks for no retry.
TEST(MagicanContainerEnvFile, AFailedWriteIsCleanedUpWithoutARetry) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  int retries = 0;
  const auto file = ContainerEnvFileTestAccess::CreateWithWriter(
      OpenDir(run.GetPath()), run.GetPath(),
      std::string(kContainerEnvDirPrefix) + "failed", kContents,
      base::BindLambdaForTesting([&retries] { ++retries; }),
      [](int fd, std::string_view contents) {
        EXPECT_TRUE(base::WriteFileDescriptor(fd, contents.substr(0, 4)));
        return false;
      });
  ASSERT_FALSE(file.has_value());
  EXPECT_EQ(retries, 0);
  EXPECT_TRUE(base::IsDirectoryEmpty(run.GetPath()));
}

}  // namespace
}  // namespace magican::runtime
