// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/owner_store.h"

#include <unistd.h>

#include <array>

#include "base/containers/span.h"
#include "base/files/scoped_temp_dir.h"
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
  base::ScopedFD read_end(base::span(wake)[0]);
  base::ScopedFD write_end(base::span(wake)[1]);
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

}  // namespace
}  // namespace magican::apps_owner
