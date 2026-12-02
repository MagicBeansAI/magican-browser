// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/automation/default_socket_policy.h"

#include "base/command_line.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::automation {
namespace {

base::CommandLine With(const char* switch_name, const char* value = nullptr) {
  base::CommandLine command_line(base::CommandLine::NO_PROGRAM);
  if (value) {
    command_line.AppendSwitchASCII(switch_name, value);
  } else {
    command_line.AppendSwitch(switch_name);
  }
  return command_line;
}

TEST(DefaultSocketPolicyTest, PlainLaunchOnTheDefaultProfileBinds) {
  const base::CommandLine plain(base::CommandLine::NO_PROGRAM);
  EXPECT_EQ(DefaultSocketSkip::kNone, GetDefaultSocketSkip(plain, true));
  EXPECT_TRUE(ShouldBindAutomationSocket(plain, true));
}

TEST(DefaultSocketPolicyTest, SkipsTestBinaries) {
  const auto browser_test = With("test-type", "browser");
  EXPECT_EQ(DefaultSocketSkip::kTestType,
            GetDefaultSocketSkip(browser_test, true));
  EXPECT_FALSE(ShouldBindAutomationSocket(browser_test, true));
  EXPECT_EQ(DefaultSocketSkip::kTestType,
            GetDefaultSocketSkip(With("test-type", "webdriver"), true));
}

TEST(DefaultSocketPolicyTest, SkipsANonDefaultUserDataDir) {
  const auto scratch = With("user-data-dir", "/tmp/scratch");
  EXPECT_EQ(DefaultSocketSkip::kNonDefaultUserDataDir,
            GetDefaultSocketSkip(scratch, false));
  EXPECT_FALSE(ShouldBindAutomationSocket(scratch, false));
}

TEST(DefaultSocketPolicyTest, SkipsEnableAutomation) {
  const auto driven = With("enable-automation");
  EXPECT_EQ(DefaultSocketSkip::kEnableAutomation,
            GetDefaultSocketSkip(driven, true));
  EXPECT_FALSE(ShouldBindAutomationSocket(driven, true));
}

// User decision (3 Dec): DevTools remote debugging and browser.sock both
// work, so a debug switch alone is no reason to skip the socket.
TEST(DefaultSocketPolicyTest, RemoteDebuggingAloneKeepsTheSocket) {
  const auto port = With("remote-debugging-port", "9222");
  EXPECT_EQ(DefaultSocketSkip::kNone, GetDefaultSocketSkip(port, true));
  EXPECT_TRUE(ShouldBindAutomationSocket(port, true));
  const auto pipe = With("remote-debugging-pipe");
  EXPECT_EQ(DefaultSocketSkip::kNone, GetDefaultSocketSkip(pipe, true));
  EXPECT_TRUE(ShouldBindAutomationSocket(pipe, true));
}

TEST(DefaultSocketPolicyTest, SkipsHeadless) {
  const auto headless = With("headless", "new");
  EXPECT_EQ(DefaultSocketSkip::kHeadless, GetDefaultSocketSkip(headless, true));
  EXPECT_FALSE(ShouldBindAutomationSocket(headless, true));
}

TEST(DefaultSocketPolicyTest, AnExplicitSocketPathOverridesEverySkip) {
  for (const char* skip : {"test-type", "enable-automation", "headless"}) {
    auto command_line = With(skip);
    command_line.AppendSwitchASCII(kAutomationSocketSwitch,
                                   "/tmp/magican-test/browser.sock");
    EXPECT_TRUE(ShouldBindAutomationSocket(command_line, true)) << skip;
    EXPECT_TRUE(ShouldBindAutomationSocket(command_line, false)) << skip;
  }
}

}  // namespace
}  // namespace magican::automation
