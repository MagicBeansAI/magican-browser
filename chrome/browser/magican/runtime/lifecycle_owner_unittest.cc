// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_owner.h"

#include <errno.h>
#include <sys/mount.h>
#include <unistd.h>

#include <string_view>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

class MagicanLifecycleOwnerTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(temp_.CreateUniqueTempDir());
    run_ = temp_.GetPath().AppendASCII("run");
    ASSERT_TRUE(base::CreateDirectory(run_));
    ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0700));
  }

  void WriteMarker(std::string_view contents, int mode = 0600) {
    const base::FilePath marker = run_.AppendASCII(kLifecycleOwnerMarker);
    ASSERT_TRUE(base::WriteFile(marker, contents));
    ASSERT_TRUE(base::SetPosixFilePermissions(marker, mode));
  }

  bool Owns() { return BrowserOwnsRuntimeLifecycle(temp_.GetPath()); }

  RelayLockResult TakeLock(base::ScopedFD* lock) {
    return TakeHostRelayLock(temp_.GetPath(), lock);
  }

  base::ScopedTempDir temp_;
  base::FilePath run_;
};

TEST(MagicanLifecycleOwner, MarkerNamesOnlyTheBrowser) {
  EXPECT_TRUE(MarkerNamesBrowser("browser"));
  EXPECT_TRUE(MarkerNamesBrowser("browser\n"));
  EXPECT_TRUE(MarkerNamesBrowser("browser\r\n"));
  EXPECT_FALSE(MarkerNamesBrowser(""));
  EXPECT_FALSE(MarkerNamesBrowser("desktop"));
  EXPECT_FALSE(MarkerNamesBrowser("Browser"));
  EXPECT_FALSE(MarkerNamesBrowser(" browser"));
  EXPECT_FALSE(MarkerNamesBrowser("browser\n\n"));
  EXPECT_FALSE(MarkerNamesBrowser("browser\nbrowser"));
}

TEST_F(MagicanLifecycleOwnerTest, BrowserMarkerHandsOverTheLifecycle) {
  WriteMarker("browser\n");
  EXPECT_TRUE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, MissingOrOtherMarkerKeepsTauri) {
  EXPECT_FALSE(Owns());
  WriteMarker("desktop\n");
  EXPECT_FALSE(Owns());
  EXPECT_FALSE(BrowserOwnsRuntimeLifecycle(base::FilePath()));
  EXPECT_FALSE(BrowserOwnsRuntimeLifecycle(base::FilePath("relative")));
}

TEST_F(MagicanLifecycleOwnerTest, SharedWritableMarkerIsIgnored) {
  WriteMarker("browser\n", 0620);
  EXPECT_FALSE(Owns());
  WriteMarker("browser\n", 0602);
  EXPECT_FALSE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, SharedWritableRunDirectoryIsIgnored) {
  WriteMarker("browser\n");
  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0770));
  EXPECT_FALSE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, SymlinkedMarkerIsIgnored) {
  const base::FilePath target = temp_.GetPath().AppendASCII("elsewhere");
  ASSERT_TRUE(base::WriteFile(target, "browser\n"));
  ASSERT_TRUE(base::SetPosixFilePermissions(target, 0600));
  ASSERT_TRUE(base::CreateSymbolicLink(
      target, run_.AppendASCII(kLifecycleOwnerMarker)));
  EXPECT_FALSE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, OversizedMarkerIsIgnored) {
  WriteMarker("browser\n                    ");
  EXPECT_FALSE(Owns());
}

TEST_F(MagicanLifecycleOwnerTest, OwnershipIgnoredVolumeIsRefused) {
  WriteMarker("browser\n");
  EXPECT_FALSE(BrowserOwnsRuntimeLifecycle(
      temp_.GetPath(), [](int, struct statfs* volume) {
        volume->f_flags = MNT_IGNORE_OWNERSHIP;
        return 0;
      }));
  EXPECT_FALSE(BrowserOwnsRuntimeLifecycle(
      temp_.GetPath(), [](int, struct statfs*) { return -1; }));
}

// Self r1 m3: only the owner that holds the per-user lock relays.
TEST(MagicanLifecycleOwner, RelayNeedsOwnershipAndTheLock) {
  EXPECT_TRUE(ShouldRelay(true, RelayLockResult::kTaken));
  EXPECT_FALSE(ShouldRelay(true, RelayLockResult::kHeldElsewhere));
  EXPECT_FALSE(ShouldRelay(true, RelayLockResult::kRefused));
  EXPECT_FALSE(ShouldRelay(false, RelayLockResult::kTaken));
  EXPECT_FALSE(ShouldRelay(false, RelayLockResult::kHeldElsewhere));
}

TEST(MagicanLifecycleOwner, FlockAnswersMapToLockResults) {
  EXPECT_EQ(RelayLockResultFor(0, 0), RelayLockResult::kTaken);
  EXPECT_EQ(RelayLockResultFor(-1, EWOULDBLOCK),
            RelayLockResult::kHeldElsewhere);
  EXPECT_EQ(RelayLockResultFor(-1, EBADF), RelayLockResult::kRefused);
  EXPECT_EQ(RelayLockResultFor(-1, ENOLCK), RelayLockResult::kRefused);
}

// A second open of the lock stands in for a second browser process: flock
// locks belong to the open file, so they conflict within one process too.
TEST_F(MagicanLifecycleOwnerTest, RelayLockIsHeldByOneHolderAtATime) {
  base::ScopedFD first;
  ASSERT_EQ(TakeLock(&first), RelayLockResult::kTaken);
  EXPECT_TRUE(first.is_valid());
  int mode = 0;
  ASSERT_TRUE(
      base::GetPosixFilePermissions(run_.AppendASCII(kHostRelayLock), &mode));
  EXPECT_EQ(mode & 0077, 0);

  base::ScopedFD second;
  EXPECT_EQ(TakeLock(&second), RelayLockResult::kHeldElsewhere);
  EXPECT_FALSE(second.is_valid());

  // Stopping the relay closes the lock, and the next taker gets it.
  first.reset();
  EXPECT_EQ(TakeLock(&second), RelayLockResult::kTaken);
  EXPECT_TRUE(second.is_valid());
}

TEST_F(MagicanLifecycleOwnerTest, SharedWritableRelayLockIsRefused) {
  const base::FilePath path = run_.AppendASCII(kHostRelayLock);
  ASSERT_TRUE(base::WriteFile(path, ""));
  ASSERT_TRUE(base::SetPosixFilePermissions(path, 0620));
  base::ScopedFD lock;
  EXPECT_EQ(TakeLock(&lock), RelayLockResult::kRefused);
  EXPECT_FALSE(lock.is_valid());
}

TEST_F(MagicanLifecycleOwnerTest, RelayLockUnderASharedRunDirectoryIsRefused) {
  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0770));
  base::ScopedFD lock;
  EXPECT_EQ(TakeLock(&lock), RelayLockResult::kRefused);
  EXPECT_FALSE(base::PathExists(run_.AppendASCII(kHostRelayLock)));
}

TEST_F(MagicanLifecycleOwnerTest, SymlinkedRelayLockIsRefused) {
  const base::FilePath target = temp_.GetPath().AppendASCII("elsewhere");
  ASSERT_TRUE(base::WriteFile(target, ""));
  ASSERT_TRUE(base::SetPosixFilePermissions(target, 0600));
  ASSERT_TRUE(
      base::CreateSymbolicLink(target, run_.AppendASCII(kHostRelayLock)));
  base::ScopedFD lock;
  EXPECT_EQ(TakeLock(&lock), RelayLockResult::kRefused);
  EXPECT_FALSE(lock.is_valid());
}

TEST_F(MagicanLifecycleOwnerTest,
       RelayLockOnAnOwnershipIgnoredVolumeIsRefused) {
  base::ScopedFD lock;
  EXPECT_EQ(TakeHostRelayLock(temp_.GetPath(), &lock,
                              [](int, struct statfs* volume) {
                                volume->f_flags = MNT_IGNORE_OWNERSHIP;
                                return 0;
                              }),
            RelayLockResult::kRefused);
  EXPECT_FALSE(lock.is_valid());
  EXPECT_EQ(TakeHostRelayLock(base::FilePath("relative"), &lock),
            RelayLockResult::kRefused);
}

}  // namespace
}  // namespace magican::runtime
