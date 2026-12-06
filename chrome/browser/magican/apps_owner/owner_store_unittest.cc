// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/owner_store.h"

#include <unistd.h>

#include <array>

#include "base/files/scoped_temp_dir.h"
#include "base/posix/sysctl.h"
#include "base/uuid.h"
#include "chrome/browser/magican/apps_owner/desktop_cua_fence.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::apps_owner {
namespace {

TEST(AppsOwnerStoreTest, PhysicalLeaseIsSharedAndAQueuedWaitCanBeCancelled) {
  base::ScopedTempDir app_data;
  ASSERT_TRUE(app_data.CreateUniqueTempDirUnderPath(base::FilePath("/tmp")));
  const auto store = StateDirectory::OpenAppData(app_data.GetPath());
  ASSERT_TRUE(store.has_value());
  const auto legacy = store->OpenPrivateChild(kOwnerDirectory, /*create=*/true);
  ASSERT_TRUE(legacy.has_value());
  const auto typed = store->OpenPrivateChild(kOwnerDirectory);
  ASSERT_TRUE(typed.has_value());

  auto lease =
      legacy->AcquireCuaIoLease(base::TimeTicks::Now() + base::Seconds(1), -1);
  ASSERT_TRUE(lease.has_value());
  const auto busy = typed->AcquireCuaIoLease(
      base::TimeTicks::Now() + base::Milliseconds(20), -1);
  ASSERT_FALSE(busy.has_value());
  EXPECT_EQ(busy.error(), StoreError::kBusy);

  std::array<int, 2> wake{};
  ASSERT_EQ(pipe(wake.data()), 0);
  base::ScopedFD read_end{wake[0]};
  base::ScopedFD write_end{wake[1]};
  write_end.reset();
  const auto cancelled = typed->AcquireCuaIoLease(
      base::TimeTicks::Now() + base::Seconds(1), read_end.get());
  ASSERT_FALSE(cancelled.has_value());
  EXPECT_EQ(cancelled.error(), StoreError::kUnavailable);

  lease->reset();
  EXPECT_TRUE(
      typed->AcquireCuaIoLease(base::TimeTicks::Now() + base::Seconds(1), -1)
          .has_value());
}

TEST(AppsOwnerStoreTest, ADeadBootSettlesTheFenceBeforeTypedAdmission) {
  base::ScopedTempDir app_data;
  ASSERT_TRUE(app_data.CreateUniqueTempDirUnderPath(base::FilePath("/tmp")));
  const auto store = StateDirectory::OpenAppData(app_data.GetPath());
  ASSERT_TRUE(store.has_value());
  const auto legacy = store->OpenPrivateChild(kOwnerDirectory, /*create=*/true);
  ASSERT_TRUE(legacy.has_value());
  ASSERT_TRUE(legacy->Replace(kOwnerMarker, "browser", 16).has_value());
  const auto typed = OwnerStore::OpenForBrowser(app_data.GetPath());
  ASSERT_TRUE(typed.has_value());

  const auto boot = base::StringSysctlByName("kern.bootsessionuuid");
  ASSERT_TRUE(boot);
  const auto current_boot = base::Uuid::ParseCaseInsensitive(*boot);
  const auto old_boot = base::Uuid::ParseLowercase(
      "1afaa761-79fe-4944-8a40-cc39b909bb24");
  ASSERT_TRUE(current_boot.is_valid());
  ASSERT_NE(current_boot, old_boot);

  const CuaDaemonGeneration old_generation = {
      base::FilePath("/tmp/test-cua.sock"), getpid(), 1, 0,
      old_boot.AsLowercaseString()};
  {
    const auto lease =
        legacy->AcquireCuaIoLease(base::TimeTicks::Now() + base::Seconds(1), -1);
    ASSERT_TRUE(lease.has_value());
    ASSERT_TRUE(RecordCuaFence(*legacy, old_generation));
  }
  const auto pending = ReadCuaFence(*legacy);
  ASSERT_TRUE(pending.has_value());
  EXPECT_EQ(*pending, old_generation);
  const auto lease =
      typed->AcquireCuaIoLease(base::TimeTicks::Now() + base::Seconds(1), -1);
  ASSERT_TRUE(lease.has_value());
  const auto settled = ReadCuaFence(*legacy);
  ASSERT_TRUE(settled.has_value());
  EXPECT_FALSE(*settled);
}

}  // namespace
}  // namespace magican::apps_owner
