// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/notifications/magican_approvals_notification_handler.h"

#include <optional>
#include <string>

#include "base/functional/bind.h"
#include "chrome/test/base/testing_profile.h"
#include "content/public/test/browser_task_environment.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace {

constexpr char kNotificationId[] = "magican-pending-approvals-test";
constexpr char kReplacementId[] = "magican-pending-approvals-replacement";

class MagicanApprovalsNotificationHandlerTest : public testing::Test {
 protected:
  void TearDown() override {
    MagicanApprovalsNotificationHandler::ClearOpenCallback(profile_,
                                                           kNotificationId);
    MagicanApprovalsNotificationHandler::ClearOpenCallback(profile_,
                                                           kReplacementId);
  }

  void Register(const std::string& notification_id, int* opened) {
    MagicanApprovalsNotificationHandler::SetOpenCallback(
        profile_, notification_id,
        base::BindRepeating([](int* count) { ++*count; }, opened));
  }

  bool ClickFor(Profile& profile,
                const std::string& notification_id,
                std::optional<int> action_index) {
    bool completed = false;
    handler_.OnClick(
        &profile, GURL(), notification_id, action_index, std::nullopt,
        base::BindOnce([](bool* done) { *done = true; }, &completed));
    return completed;
  }

  bool Click(std::optional<int> action_index) {
    return ClickFor(profile_, kNotificationId, action_index);
  }

  content::BrowserTaskEnvironment task_environment_;
  TestingProfile profile_;
  MagicanApprovalsNotificationHandler handler_;
};

TEST_F(MagicanApprovalsNotificationHandlerTest, BodyClickOpensAndCompletes) {
  int opened = 0;
  Register(kNotificationId, &opened);
  EXPECT_TRUE(Click(std::nullopt));
  EXPECT_EQ(opened, 1);
}

TEST_F(MagicanApprovalsNotificationHandlerTest, OpenActionOpensToo) {
  int opened = 0;
  Register(kNotificationId, &opened);
  EXPECT_TRUE(Click(0));
  EXPECT_EQ(opened, 1);
}

TEST_F(MagicanApprovalsNotificationHandlerTest, NoCallbackStillCompletes) {
  EXPECT_TRUE(Click(std::nullopt));
}

TEST_F(MagicanApprovalsNotificationHandlerTest, ClearedCallbackIsNotRun) {
  int opened = 0;
  Register(kNotificationId, &opened);
  MagicanApprovalsNotificationHandler::ClearOpenCallback(profile_,
                                                         kNotificationId);
  EXPECT_TRUE(Click(std::nullopt));
  EXPECT_EQ(opened, 0);
}

TEST_F(MagicanApprovalsNotificationHandlerTest, CloseCompletesWithoutOpening) {
  int opened = 0;
  Register(kNotificationId, &opened);
  bool completed = false;
  handler_.OnClose(&profile_, GURL(), kNotificationId,
                   /*by_user=*/true,
                   base::BindOnce([](bool* done) { *done = true; },
                                  &completed));
  EXPECT_TRUE(completed);
  EXPECT_EQ(opened, 0);
}

TEST_F(MagicanApprovalsNotificationHandlerTest, OtherProfileCannotOpen) {
  TestingProfile other_profile;
  int opened = 0;
  Register(kNotificationId, &opened);
  EXPECT_TRUE(ClickFor(other_profile, kNotificationId, std::nullopt));
  EXPECT_EQ(opened, 0);
}

TEST_F(MagicanApprovalsNotificationHandlerTest, RetiredIdCannotOpenReplacement) {
  int opened = 0;
  Register(kNotificationId, &opened);
  Register(kReplacementId, &opened);
  MagicanApprovalsNotificationHandler::ClearOpenCallback(profile_,
                                                         kNotificationId);
  EXPECT_TRUE(Click(std::nullopt));
  EXPECT_EQ(opened, 0);
  EXPECT_TRUE(ClickFor(profile_, kReplacementId, 0));
  EXPECT_EQ(opened, 1);
}

}  // namespace
