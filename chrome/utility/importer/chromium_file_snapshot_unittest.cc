// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/utility/importer/chromium_file_snapshot.h"

#include <memory>
#include <string>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/test/bind.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/common/importer/chromium_import_test_util.h"
#include "sql/database.h"
#include "sql/statement.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace {

using Error = ChromiumFileSnapshot::Error;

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

TEST_F(ChromiumFileSnapshotTest, RetriesWhenACompanionChangesDuringCopy) {
  ASSERT_TRUE(profile_->WriteHistory(
      {{.url = "https://example.com/", .last_visit = base::Time::Now()}}));
  ASSERT_TRUE(profile_->WriteRawFile("History-wal", ""));

  ChromiumFileSnapshot snapshot(profile_->path());
  ASSERT_TRUE(snapshot.Init(temp_root_.GetPath()));
  int attempts = 0;
  snapshot.set_copy_hook_for_testing(
      base::BindLambdaForTesting([&](int attempt) {
        ++attempts;
        // The source checkpoints and drops its WAL during the first copy.
        if (attempt == 0) {
          ASSERT_TRUE(
              base::DeleteFile(profile_->path().AppendASCII("History-wal")));
        }
      }));
  auto db = snapshot.OpenSqliteCopy("History", 1024 * 1024);
  EXPECT_TRUE(db.has_value());
  EXPECT_EQ(2, attempts);
  EXPECT_FALSE(base::PathExists(
      snapshot.temp_dir_for_testing().AppendASCII("History-wal")));
}

TEST_F(ChromiumFileSnapshotTest, KeepsChangingSourceIsUnreadable) {
  ASSERT_TRUE(profile_->WriteHistory(
      {{.url = "https://example.com/", .last_visit = base::Time::Now()}}));

  ChromiumFileSnapshot snapshot(profile_->path());
  ASSERT_TRUE(snapshot.Init(temp_root_.GetPath()));
  snapshot.set_copy_hook_for_testing(
      base::BindLambdaForTesting([&](int attempt) {
        // A companion appears or grows during every copy.
        ASSERT_TRUE(profile_->WriteRawFile("History-journal",
                                           std::string(attempt + 1, 'j')));
      }));
  auto db = snapshot.OpenSqliteCopy("History", 1024 * 1024);
  ASSERT_FALSE(db.has_value());
  EXPECT_EQ(Error::kUnreadable, db.error());
}

TEST_F(ChromiumFileSnapshotTest, NeedsAnExistingParent) {
  ChromiumFileSnapshot no_parent(profile_->path());
  EXPECT_FALSE(no_parent.Init(base::FilePath()));
  ChromiumFileSnapshot missing_parent(profile_->path());
  EXPECT_FALSE(
      missing_parent.Init(temp_root_.GetPath().AppendASCII("does-not-exist")));
}

}  // namespace
