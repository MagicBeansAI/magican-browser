// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/launch_agent_mac.h"

#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

constexpr uid_t kUid = 501;
constexpr char kTarget[] = "gui/501/ai.magicbeans.magican.backend";

using Args = std::vector<std::string>;

// Answers each call from a script and records the argv it was given.
class FakeRunner : public LaunchctlRunner {
 public:
  explicit FakeRunner(std::deque<LaunchctlResult> results);
  ~FakeRunner() override;

  LaunchctlResult Run(const Args& args) override;

  const std::vector<Args>& calls() const { return calls_; }

 private:
  std::deque<LaunchctlResult> results_;
  std::vector<Args> calls_;
};

FakeRunner::FakeRunner(std::deque<LaunchctlResult> results)
    : results_(std::move(results)) {}

FakeRunner::~FakeRunner() = default;

LaunchctlResult FakeRunner::Run(const Args& args) {
  calls_.push_back(args);
  if (results_.empty()) {
    ADD_FAILURE() << "unexpected launchctl call";
    return {};
  }
  LaunchctlResult next = std::move(results_.front());
  results_.pop_front();
  return next;
}

LaunchctlResult Ok() {
  return {true, ""};
}

LaunchctlResult Fail(std::string output) {
  return {false, std::move(output)};
}

TEST(MagicanLaunchAgent, BuildsTauriArgv) {
  EXPECT_EQ(GuiDomain(kUid), "gui/501");
  EXPECT_EQ(ServiceTarget(kUid), kTarget);
  EXPECT_EQ(EnableArgs(kUid), (Args{"enable", kTarget}));
  EXPECT_EQ(DisableArgs(kUid), (Args{"disable", kTarget}));
  EXPECT_EQ(BootoutArgs(kUid), (Args{"bootout", kTarget}));
  EXPECT_EQ(KickstartArgs(kUid, false), (Args{"kickstart", kTarget}));
  EXPECT_EQ(KickstartArgs(kUid, true), (Args{"kickstart", "-k", kTarget}));
  // A path with spaces stays one argument.
  EXPECT_EQ(BootstrapArgs(kUid, base::FilePath("/Users/a b/x.plist")),
            (Args{"bootstrap", "gui/501", "/Users/a b/x.plist"}));
}

TEST(MagicanLaunchAgent, FailureTextKeepsTheFirstLineOnly) {
  EXPECT_EQ(CommandFailure("do it", Fail("\n  first line  \nsecond line\n")),
            "Could not do it: first line");
  EXPECT_EQ(CommandFailure("do it", Fail("")),
            "Could not do it: unknown operating-system error");
}

TEST(MagicanLaunchAgent, StartKicksAnEnabledService) {
  FakeRunner runner({Ok(), Ok()});
  EXPECT_TRUE(EnsureServiceStarted(runner, kUid, base::FilePath("/p.plist"))
                  .has_value());
  EXPECT_EQ(runner.calls(),
            (std::vector<Args>{EnableArgs(kUid), KickstartArgs(kUid, false)}));
}

TEST(MagicanLaunchAgent, StartBootstrapsWhenTheKickstartFails) {
  FakeRunner runner({Ok(), Fail("not loaded"), Ok(), Ok()});
  const base::FilePath plist("/p.plist");
  EXPECT_TRUE(EnsureServiceStarted(runner, kUid, plist).has_value());
  EXPECT_EQ(runner.calls(),
            (std::vector<Args>{EnableArgs(kUid), KickstartArgs(kUid, false),
                               BootstrapArgs(kUid, plist),
                               KickstartArgs(kUid, false)}));
}

TEST(MagicanLaunchAgent, StartReportsEachFailingStep) {
  {
    FakeRunner runner({Fail("denied")});
    EXPECT_EQ(
        EnsureServiceStarted(runner, kUid, base::FilePath("/p.plist")).error(),
        "Could not enable the installed Magician backend: denied");
  }
  {
    FakeRunner runner({Ok(), Fail(""), Fail("Bootstrap failed: 5\nmore")});
    EXPECT_EQ(
        EnsureServiceStarted(runner, kUid, base::FilePath("/p.plist")).error(),
        "Could not register the installed Magician backend: "
        "Bootstrap failed: 5");
  }
  {
    FakeRunner runner({Ok(), Fail(""), Ok(), Fail("again")});
    EXPECT_EQ(
        EnsureServiceStarted(runner, kUid, base::FilePath("/p.plist")).error(),
        "Could not start the installed Magician backend: again");
  }
  {
    FakeRunner runner({Ok(), Fail("")});
    EXPECT_EQ(EnsureServiceStarted(runner, kUid, base::FilePath()).error(),
              "Could not locate the home directory for LaunchAgents");
  }
}

TEST(MagicanLaunchAgent, RestartKillsAndKicks) {
  FakeRunner runner({Ok()});
  EXPECT_TRUE(RestartService(runner, kUid).has_value());
  EXPECT_EQ(runner.calls(), (std::vector<Args>{KickstartArgs(kUid, true)}));

  FakeRunner failing({Fail("no such service\nx")});
  EXPECT_EQ(RestartService(failing, kUid).error(),
            "Could not restart the native Magician backend: no such service");
}

TEST(MagicanLaunchAgent, StopDisablesThenBootsOut) {
  FakeRunner runner({Fail("ignored"), Ok()});
  EXPECT_TRUE(StopService(runner, kUid).has_value());
  EXPECT_EQ(runner.calls(),
            (std::vector<Args>{DisableArgs(kUid), BootoutArgs(kUid)}));
}

TEST(MagicanLaunchAgent, StopToleratesAServiceThatIsNotLoaded) {
  FakeRunner runner(
      {Ok(), Fail("Boot-out failed: 113: Could not find service \"x\"\n")});
  EXPECT_TRUE(StopService(runner, kUid).has_value());
}

TEST(MagicanLaunchAgent, StopReportsOtherFailures) {
  FakeRunner runner({Ok(), Fail("Boot-out failed: 5: I/O error\ndetail")});
  EXPECT_EQ(StopService(runner, kUid).error(),
            "Could not stop the native Magician backend: "
            "Boot-out failed: 5: I/O error");
}

}  // namespace
}  // namespace magican::runtime
