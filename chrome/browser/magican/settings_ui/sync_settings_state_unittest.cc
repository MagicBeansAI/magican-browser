// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/settings_ui/sync_settings_state.h"

#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::settings_ui {
namespace {

TEST(SyncSettingsStateTest, ReservationLastsUntilTheFinalOperationReference) {
  content::BrowserTaskEnvironment task_environment;
  auto join = SyncIdHold::TryAcquire("first");
  ASSERT_TRUE(join);
  auto callback = join;
  EXPECT_FALSE(SyncIdHold::TryAcquire("first"));
  EXPECT_TRUE(SyncIdHold::TryAcquire("second"));
  join.reset();
  EXPECT_FALSE(SyncIdHold::TryAcquire("first"));
  callback.reset();
  EXPECT_TRUE(SyncIdHold::TryAcquire("first"));
}

}  // namespace
}  // namespace magican::settings_ui
