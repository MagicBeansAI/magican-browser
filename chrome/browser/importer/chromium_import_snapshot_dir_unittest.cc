// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/importer/chromium_import_snapshot_dir.h"

#include <memory>
#include <string>
#include <string_view>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/strings/strcat.h"
#include "base/strings/string_view_util.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/common/importer/profile_import.mojom.h"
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

TEST_F(ChromiumImportSnapshotDirTest, StaleWorkspaceBookmarkMirrorsRefuseCopy) {
  const std::string cleartext = R"({"roots":{"other":{"children":[]}}})";
  const std::string changed = R"({"roots":{"other":{"children":[
      {"type":"url","name":"New","url":"https://example.invalid/"}]}}})";
  const auto decrypt = [](const std::string& input, std::string* output) {
    *output = input;  // This tests the comparison with a known decrypt result.
    return true;
  };
  for (std::string_view store : {"Bookmarks", "AccountBookmarks"}) {
    SCOPED_TRACE(store);
    base::ScopedTempDir source;
    ASSERT_TRUE(source.CreateUniqueTempDir());
    const auto clear_path = source.GetPath().AppendASCII(store);
    const auto encrypted_path =
        source.GetPath().AppendASCII(base::StrCat({"Encrypted", store, "2"}));
    ASSERT_TRUE(base::WriteFile(clear_path, cleartext));
    ASSERT_TRUE(base::WriteFile(encrypted_path, changed));
    EXPECT_FALSE(
        importer::ReadVerifiedWorkspaceBookmarks(source.GetPath(), decrypt));

    ASSERT_TRUE(base::WriteFile(encrypted_path, cleartext));
    const auto verified =
        importer::ReadVerifiedWorkspaceBookmarks(source.GetPath(), decrypt);
    ASSERT_TRUE(verified);
    const auto& store_bytes =
        store == "Bookmarks" ? verified->local : verified->account;
    EXPECT_EQ(cleartext, base::as_string_view(base::span(store_bytes)));
  }
}

TEST_F(ChromiumImportSnapshotDirTest, EncryptedOnlyWorkspaceBookmarkStores) {
  const std::string local = R"({"roots":{"bookmark_bar":{"children":[]}}})";
  const std::string account = R"({"roots":{"other":{"children":[]}}})";
  const auto decrypt = [](const std::string& input, std::string* output) {
    constexpr std::string_view prefix = "encrypted:";
    if (!input.starts_with(prefix)) {
      return false;
    }
    *output = input.substr(prefix.size());
    return true;
  };

  const auto& source = root_.GetPath();
  ASSERT_TRUE(base::WriteFile(source.AppendASCII("EncryptedBookmarks2"),
                              "encrypted:" + local));
  ASSERT_TRUE(base::WriteFile(source.AppendASCII("EncryptedAccountBookmarks"),
                              "encrypted:" + account));
  const auto verified =
      importer::ReadVerifiedWorkspaceBookmarks(source, decrypt);
  ASSERT_TRUE(verified);
  EXPECT_EQ(local, base::as_string_view(base::span(verified->local)));
  EXPECT_EQ(account, base::as_string_view(base::span(verified->account)));
  EXPECT_FALSE(base::PathExists(source.AppendASCII("Bookmarks")));
  EXPECT_FALSE(base::PathExists(source.AppendASCII("AccountBookmarks")));

  // A conflicting obsolete local copy and a current copy cannot authorize
  // retirement, even when no unencrypted mirror is present.
  ASSERT_TRUE(base::WriteFile(source.AppendASCII("EncryptedBookmarks"),
                              "encrypted:" + account));
  EXPECT_FALSE(importer::ReadVerifiedWorkspaceBookmarks(source, decrypt));
  ASSERT_TRUE(base::DeleteFile(source.AppendASCII("EncryptedBookmarks")));
  ASSERT_TRUE(
      base::WriteFile(source.AppendASCII("EncryptedBookmarks2"), "bad"));
  EXPECT_FALSE(importer::ReadVerifiedWorkspaceBookmarks(source, decrypt));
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
