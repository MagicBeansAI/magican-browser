// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/shell/magican_os_url_hook.h"

#include <string>
#include <vector>

#include "base/command_line.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/magican/shell/magican_os_url_rules.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace magican::shell {
namespace {

struct Routed {
  std::string url;
  bool profile_allowed;
};

std::vector<Routed>& Log() {
  static std::vector<Routed> log;
  return log;
}

void RecordingRouter(const GURL& url,
                     base::WeakPtr<Profile> launch_profile,
                     bool profile_allowed) {
  Log().push_back({url.spec(), profile_allowed});
}

base::CommandLine Launch(std::vector<std::string> args) {
  base::CommandLine command_line(base::CommandLine::NO_PROGRAM);
  for (const std::string& arg : args) {
    command_line.AppendArg(arg);
  }
  return command_line;
}

class MagicanOsUrlHookTest : public testing::Test {
 protected:
  void SetUp() override {
    Log().clear();
    // Drop anything an earlier test left queued, and any router.
    SetOsUrlRouterAndFlush(nullptr);
  }
  void TearDown() override { SetOsUrlRouterAndFlush(nullptr); }
};

TEST(MagicanOsUrlProfileGateTest, OnlyARegularUsableProfileIsAllowed) {
  EXPECT_TRUE(OsUrlProfileAllowed(true, true, false));
  // The profile picker, or Incognito forced by policy.
  EXPECT_FALSE(OsUrlProfileAllowed(false, true, false));
  // No profile to open in.
  EXPECT_FALSE(OsUrlProfileAllowed(true, false, false));
  // A private or guest launch.
  EXPECT_FALSE(OsUrlProfileAllowed(true, true, true));
  EXPECT_FALSE(OsUrlProfileAllowed(false, false, true));
}

TEST(MagicanOsUrlProfileGateTest, ShellServesOnlyTheLaunchsProfile) {
  int a = 0;
  int b = 0;
  EXPECT_TRUE(ShellCanServeLaunchProfile(&a, &a));
  EXPECT_FALSE(ShellCanServeLaunchProfile(&a, &b));
  // No profile on either side yet: nothing contradicts the launch.
  EXPECT_TRUE(ShellCanServeLaunchProfile(nullptr, &b));
  EXPECT_TRUE(ShellCanServeLaunchProfile(&a, nullptr));
  EXPECT_TRUE(ShellCanServeLaunchProfile(nullptr, nullptr));
}

TEST_F(MagicanOsUrlHookTest, ColdLaunchQueuesWithItsProfileDecision) {
  SetOsUrlRouterAndFlush(&RecordingRouter);
  Log().clear();
  // Before a router is registered the argument is queued, allowed or not.
  SetOsUrlRouterAndFlush(nullptr);
  QueueOsUrlsFromCommandLine(Launch({"magican://home"}), {}, true, true);
  QueueOsUrlsFromCommandLine(Launch({"magican://attention"}), {}, false, true);
  EXPECT_TRUE(Log().empty());
  SetOsUrlRouterAndFlush(&RecordingRouter);
  ASSERT_EQ(Log().size(), 2u);
  EXPECT_EQ(Log()[0].url, "magican://home");
  EXPECT_TRUE(Log()[0].profile_allowed);
  EXPECT_EQ(Log()[1].url, "magican://attention");
  EXPECT_FALSE(Log()[1].profile_allowed);
}

TEST_F(MagicanOsUrlHookTest, ProcessStartupQueuesEvenWithARouter) {
  SetOsUrlRouterAndFlush(&RecordingRouter);
  QueueOsUrlsFromCommandLine(Launch({"magican://home"}), {}, true,
                             /*process_startup=*/true);
  EXPECT_TRUE(Log().empty());
  SetOsUrlRouterAndFlush(&RecordingRouter);
  ASSERT_EQ(Log().size(), 1u);
}

TEST_F(MagicanOsUrlHookTest, WarmLaunchRoutesAtOnceWithItsDecision) {
  SetOsUrlRouterAndFlush(&RecordingRouter);
  QueueOsUrlsFromCommandLine(Launch({"magican://home"}), {}, false,
                             /*process_startup=*/false);
  ASSERT_EQ(Log().size(), 1u);
  EXPECT_FALSE(Log()[0].profile_allowed);
}

TEST_F(MagicanOsUrlHookTest, OtherArgumentsAreIgnored) {
  SetOsUrlRouterAndFlush(&RecordingRouter);
  QueueOsUrlsFromCommandLine(
      Launch({"https://example.com/", "file.html", "magican-desktop://x"}), {},
      true, false);
  EXPECT_TRUE(Log().empty());
}

TEST_F(MagicanOsUrlHookTest, FlushDrainsTheQueueOnce) {
  QueueOsUrlsFromCommandLine(Launch({"magican://home"}), {}, true, true);
  SetOsUrlRouterAndFlush(&RecordingRouter);
  SetOsUrlRouterAndFlush(&RecordingRouter);
  EXPECT_EQ(Log().size(), 1u);
}

}  // namespace
}  // namespace magican::shell
