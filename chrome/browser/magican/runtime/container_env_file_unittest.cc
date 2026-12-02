// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_env_file.h"

#include <fcntl.h>
#include <sys/stat.h>

#include <initializer_list>
#include <memory>
#include <string>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/posix/eintr_wrapper.h"
#include "base/time/time.h"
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
  RemoveStaleContainerEnvFiles(fd.get(), run.GetPath(), base::Time::Max());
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
  RemoveStaleContainerEnvFiles(fd.get(), run.GetPath(), base::Time::Max());
  EXPECT_TRUE(base::PathExists(target));
}

// Self r2 n1: with a cutoff, only directories last modified before it go.
TEST(MagicanContainerEnvFile, StaleRemovalKeepsWhatIsNewerThanTheCutoff) {
  base::ScopedTempDir run;
  ASSERT_TRUE(run.CreateUniqueTempDir());
  const base::Time now = base::Time::Now();
  const base::FilePath old_dir =
      run.GetPath().Append(std::string(kContainerEnvDirPrefix) + "old");
  const base::FilePath young_dir =
      run.GetPath().Append(std::string(kContainerEnvDirPrefix) + "young");
  for (const base::FilePath& dir : {old_dir, young_dir}) {
    ASSERT_TRUE(base::CreateDirectory(dir));
    ASSERT_TRUE(base::WriteFile(dir.Append(kContainerEnvFileName), kContents));
  }
  const base::Time an_hour_ago = now - base::Hours(1);
  ASSERT_TRUE(base::TouchFile(old_dir, an_hour_ago, an_hour_ago));
  const base::ScopedFD fd = OpenDir(run.GetPath());
  RemoveStaleContainerEnvFiles(fd.get(), run.GetPath(),
                               now - base::Minutes(10));
  EXPECT_FALSE(base::PathExists(old_dir));
  EXPECT_TRUE(base::PathExists(young_dir.Append(kContainerEnvFileName)));
  RemoveStaleContainerEnvFiles(fd.get(), run.GetPath(), base::Time::Max());
  EXPECT_FALSE(base::PathExists(young_dir));
}

}  // namespace
}  // namespace magican::runtime
