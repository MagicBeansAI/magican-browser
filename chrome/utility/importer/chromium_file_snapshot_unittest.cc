// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/chromium_file_snapshot.h"

#include <memory>
#include <string>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/common/importer/chromium_import_test_util.h"
#include "sql/database.h"
#include "sql/statement.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {

using Error = ChromiumFileSnapshot::Error;

int CountEntries(const base::FilePath& dir) {
  int count = 0;
  base::FileEnumerator enumerator(
      dir, false,
      base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = enumerator.Next(); !path.empty();
       path = enumerator.Next()) {
    ++count;
  }
  return count;
}

class ChromiumFileSnapshotTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(source_root_.CreateUniqueTempDir());
    ASSERT_TRUE(temp_root_.CreateUniqueTempDir());
    profile_ = std::make_unique<importer::test::ChromiumProfileFixture>(
        source_root_.GetPath(), "Default");
    ASSERT_TRUE(profile_->Create());
  }

  base::ScopedTempDir source_root_;
  base::ScopedTempDir temp_root_;
  std::unique_ptr<importer::test::ChromiumProfileFixture> profile_;
};

TEST_F(ChromiumFileSnapshotTest, OpensCopyNotOriginal) {
  ASSERT_TRUE(profile_->WriteHistory(
      {{.url = "https://example.com/", .last_visit = base::Time::Now()}}));

  base::FilePath temp_dir;
  {
    ChromiumFileSnapshot snapshot(profile_->path());
    ASSERT_TRUE(snapshot.Init(temp_root_.GetPath()));
    temp_dir = snapshot.temp_dir_for_testing();
    EXPECT_EQ(temp_root_.GetPath(), temp_dir.DirName());
#if BUILDFLAG(IS_POSIX)
    int mode = 0;
    ASSERT_TRUE(base::GetPosixFilePermissions(temp_dir, &mode));
    EXPECT_EQ(base::FILE_PERMISSION_USER_MASK, mode);
#endif

    auto db = snapshot.OpenSqliteCopy("History", 1024 * 1024);
    ASSERT_TRUE(db.has_value());
    EXPECT_TRUE(base::PathExists(temp_dir.AppendASCII("History")));
    sql::Statement s((*db)->GetUniqueStatement("SELECT COUNT(*) FROM urls"));
    ASSERT_TRUE(s.Step());
    EXPECT_EQ(1, s.ColumnInt(0));
  }
  // The copies are gone with the snapshot; the original is untouched.
  EXPECT_FALSE(base::PathExists(temp_dir));
  EXPECT_TRUE(base::PathExists(profile_->path().AppendASCII("History")));
}

TEST_F(ChromiumFileSnapshotTest, Errors) {
  ChromiumFileSnapshot snapshot(profile_->path());
  ASSERT_TRUE(snapshot.Init(temp_root_.GetPath()));

  auto missing = snapshot.OpenSqliteCopy("Login Data", 1024);
  ASSERT_FALSE(missing.has_value());
  EXPECT_EQ(Error::kMissing, missing.error());

  ASSERT_TRUE(profile_->WriteRawFile("Web Data", std::string(4096, 'x')));
  auto too_large = snapshot.OpenSqliteCopy("Web Data", 1024);
  ASSERT_FALSE(too_large.has_value());
  EXPECT_EQ(Error::kTooLarge, too_large.error());

  ASSERT_TRUE(profile_->WriteRawFile("Favicons", std::string(8192, 'x')));
  auto corrupt = snapshot.OpenSqliteCopy("Favicons", 1024 * 1024);
  ASSERT_FALSE(corrupt.has_value());
  EXPECT_EQ(Error::kUnreadable, corrupt.error());

  auto small = snapshot.ReadSmallFile("Bookmarks", 16);
  ASSERT_FALSE(small.has_value());
  EXPECT_EQ(Error::kMissing, small.error());
  ASSERT_TRUE(profile_->WriteRawFile("Bookmarks", "0123456789abcdefXYZ"));
  small = snapshot.ReadSmallFile("Bookmarks", 16);
  ASSERT_FALSE(small.has_value());
  EXPECT_EQ(Error::kTooLarge, small.error());
  small = snapshot.ReadSmallFile("Bookmarks", 64);
  ASSERT_TRUE(small.has_value());
  EXPECT_EQ("0123456789abcdefXYZ", *small);
}

TEST_F(ChromiumFileSnapshotTest, SweepRemovesOnlyStaleSnapshots) {
  base::FilePath stale;
  ASSERT_TRUE(base::CreateTemporaryDirInDir(
      temp_root_.GetPath(), FILE_PATH_LITERAL("magican_chromium_import_"),
      &stale));
  const base::Time old_time = base::Time::Now() - base::Days(2);
  ASSERT_TRUE(base::TouchFile(stale, old_time, old_time));

  base::FilePath unrelated;
  ASSERT_TRUE(base::CreateTemporaryDirInDir(
      temp_root_.GetPath(), FILE_PATH_LITERAL("other_"), &unrelated));
  ASSERT_TRUE(base::TouchFile(unrelated, old_time, old_time));

  ChromiumFileSnapshot live(profile_->path());
  ASSERT_TRUE(live.Init(temp_root_.GetPath()));

  EXPECT_EQ(1, ChromiumFileSnapshot::SweepStale(base::Hours(6),
                                                temp_root_.GetPath()));
  EXPECT_FALSE(base::PathExists(stale));
  EXPECT_TRUE(base::PathExists(unrelated));
  EXPECT_TRUE(base::PathExists(live.temp_dir_for_testing()));
  EXPECT_EQ(2, CountEntries(temp_root_.GetPath()));
}

}  // namespace
