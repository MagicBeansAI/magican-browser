// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_import_snapshot_dir.h"

#include <memory>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {

class ChromiumImportSnapshotDirTest : public testing::Test {
 protected:
  void SetUp() override { ASSERT_TRUE(root_.CreateUniqueTempDir()); }

  base::FilePath MakeLeftover(bool with_lock_file, base::Time mtime) {
    base::FilePath dir;
    CHECK(base::CreateTemporaryDirInDir(
        root_.GetPath(), FILE_PATH_LITERAL("magican_chromium_import_"), &dir));
    CHECK(base::WriteFile(dir.AppendASCII("History"), "copy"));
    if (with_lock_file) {
      CHECK(base::WriteFile(dir.AppendASCII(".magican_import_lock"), ""));
    }
    CHECK(base::TouchFile(dir, mtime, mtime));
    return dir;
  }

  base::ScopedTempDir root_;
};

TEST_F(ChromiumImportSnapshotDirTest, CreatesPrivateDirAndDeletesIt) {
  base::FilePath path;
  {
    std::unique_ptr<ChromiumImportSnapshotDir> dir =
        ChromiumImportSnapshotDir::Create(root_.GetPath());
    ASSERT_TRUE(dir);
    path = dir->path();
    EXPECT_EQ(root_.GetPath(), path.DirName());
    EXPECT_TRUE(base::DirectoryExists(path));
#if BUILDFLAG(IS_POSIX)
    int mode = 0;
    ASSERT_TRUE(base::GetPosixFilePermissions(path, &mode));
    EXPECT_EQ(base::FILE_PERMISSION_USER_MASK, mode);
#endif
    ASSERT_TRUE(base::WriteFile(path.AppendASCII("Login Data"), "ciphertext"));
  }
  EXPECT_FALSE(base::PathExists(path));
}

TEST_F(ChromiumImportSnapshotDirTest, SweepKeepsLiveAndFreshDirs) {
  std::unique_ptr<ChromiumImportSnapshotDir> live =
      ChromiumImportSnapshotDir::Create(root_.GetPath());
  ASSERT_TRUE(live);
  const base::Time now = base::Time::Now();
  // A crash leftover with its lock file: nobody holds the lock.
  const base::FilePath crashed = MakeLeftover(true, now);
  // Interrupted creation (no lock file): only once it is old enough.
  const base::FilePath fresh_unlocked = MakeLeftover(false, now);
  const base::FilePath old_unlocked = MakeLeftover(false, now - base::Hours(1));
  base::FilePath unrelated;
  ASSERT_TRUE(base::CreateTemporaryDirInDir(
      root_.GetPath(), FILE_PATH_LITERAL("other_"), &unrelated));

  EXPECT_EQ(2, ChromiumImportSnapshotDir::SweepStale(root_.GetPath()));
  EXPECT_TRUE(base::PathExists(live->path()));
  EXPECT_FALSE(base::PathExists(crashed));
  EXPECT_TRUE(base::PathExists(fresh_unlocked));
  EXPECT_FALSE(base::PathExists(old_unlocked));
  EXPECT_TRUE(base::PathExists(unrelated));
}

}  // namespace
