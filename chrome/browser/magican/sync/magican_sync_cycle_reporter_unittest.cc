// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/sync/magican_sync_cycle_reporter.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/test/test_simple_task_runner.h"
#include "base/threading/thread.h"
#include "chrome/browser/magican/sync/magican_sync_routes.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::sync {

TEST(MagicanSyncCycleReporterTest, TransportReleaseSchedulesUiDestruction) {
  auto ui_runner = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  base::Thread sync_thread("Magican sync test");
  ASSERT_TRUE(sync_thread.Start());
  auto reporter = base::MakeRefCounted<MagicanSyncCycleReporter>(
      /*routes=*/nullptr, ui_runner);
  base::RepeatingClosure on_cycle = reporter->cycle_succeeded_closure();
  reporter.reset();
  ASSERT_FALSE(ui_runner->HasPendingTask());

  ASSERT_TRUE(sync_thread.task_runner()->PostTask(
      FROM_HERE,
      base::BindOnce([](base::RepeatingClosure callback) { callback.Reset(); },
                     std::move(on_cycle))));
  sync_thread.FlushForTesting();

  EXPECT_EQ(1u, ui_runner->NumPendingTasks());
  ui_runner->RunUntilIdle();
}

}  // namespace magican::sync
