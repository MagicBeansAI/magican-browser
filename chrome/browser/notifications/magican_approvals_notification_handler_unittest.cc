// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/notifications/magican_approvals_notification_handler.h"

#include <optional>

#include "base/functional/bind.h"
#include "base/test/task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

class MagicanApprovalsNotificationHandlerTest : public testing::Test {
 protected:
  void TearDown() override {
    MagicanApprovalsNotificationHandler::SetOpenCallback({});
  }

  // Clicks with `action_index`, and returns whether the completion ran.
  bool Click(std::optional<int> action_index) {
    bool completed = false;
    handler_.OnClick(/*profile=*/nullptr, GURL(), "magican-pending-approvals",
                     action_index, std::nullopt,
                     base::BindOnce([](bool* done) { *done = true; },
                                    &completed));
    return completed;
  }

  base::test::TaskEnvironment task_environment_;
  MagicanApprovalsNotificationHandler handler_;
};

TEST_F(MagicanApprovalsNotificationHandlerTest, BodyClickOpensAndCompletes) {
  int opened = 0;
  MagicanApprovalsNotificationHandler::SetOpenCallback(
      base::BindRepeating([](int* count) { ++*count; }, &opened));
  EXPECT_TRUE(Click(std::nullopt));
  EXPECT_EQ(opened, 1);
}

TEST_F(MagicanApprovalsNotificationHandlerTest, OpenActionOpensToo) {
  int opened = 0;
  MagicanApprovalsNotificationHandler::SetOpenCallback(
      base::BindRepeating([](int* count) { ++*count; }, &opened));
  EXPECT_TRUE(Click(0));
  EXPECT_EQ(opened, 1);
}

TEST_F(MagicanApprovalsNotificationHandlerTest, NoCallbackStillCompletes) {
  EXPECT_TRUE(Click(std::nullopt));
}

TEST_F(MagicanApprovalsNotificationHandlerTest, ClearedCallbackIsNotRun) {
  int opened = 0;
  MagicanApprovalsNotificationHandler::SetOpenCallback(
      base::BindRepeating([](int* count) { ++*count; }, &opened));
  MagicanApprovalsNotificationHandler::SetOpenCallback({});
  EXPECT_TRUE(Click(std::nullopt));
  EXPECT_EQ(opened, 0);
}

TEST_F(MagicanApprovalsNotificationHandlerTest, CloseCompletesWithoutOpening) {
  int opened = 0;
  MagicanApprovalsNotificationHandler::SetOpenCallback(
      base::BindRepeating([](int* count) { ++*count; }, &opened));
  bool completed = false;
  handler_.OnClose(nullptr, GURL(), "magican-pending-approvals",
                   /*by_user=*/true,
                   base::BindOnce([](bool* done) { *done = true; },
                                  &completed));
  EXPECT_TRUE(completed);
  EXPECT_EQ(opened, 0);
}
