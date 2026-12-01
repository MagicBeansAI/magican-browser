// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/activation_restart.h"

#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

constexpr uid_t kUid = 501;
constexpr char kPlist[] =
    "/Users/a/Library/LaunchAgents/ai.magicbeans.magican.backend.plist";

using Args = std::vector<std::string>;

class ScriptedLaunchctl : public LaunchctlRunner {
 public:
  explicit ScriptedLaunchctl(std::deque<bool> successes);
  ~ScriptedLaunchctl() override;

  LaunchctlResult Run(const Args& args) override;

  std::vector<Args> calls;

 private:
  std::deque<bool> successes_;
};

ScriptedLaunchctl::ScriptedLaunchctl(std::deque<bool> successes)
    : successes_(std::move(successes)) {}

ScriptedLaunchctl::~ScriptedLaunchctl() = default;

LaunchctlResult ScriptedLaunchctl::Run(const Args& args) {
  calls.push_back(args);
  if (successes_.empty()) {
    ADD_FAILURE() << "unexpected launchctl call";
    return {};
  }
  const bool success = successes_.front();
  successes_.pop_front();
  return {success, success ? "" : "launchctl said no"};
}

class ScriptedCli : public ContainerCli {
 public:
  explicit ScriptedCli(std::deque<ToolResult> results);
  ~ScriptedCli() override;

  ContainerTool tool() const override;
  ToolResult Run(const Args& args, base::TimeDelta timeout) override;

  std::vector<Args> calls;

 private:
  std::deque<ToolResult> results_;
};

ScriptedCli::ScriptedCli(std::deque<ToolResult> results)
    : results_(std::move(results)) {}

ScriptedCli::~ScriptedCli() = default;

ContainerTool ScriptedCli::tool() const {
  return ContainerTool::kDocker;
}

ToolResult ScriptedCli::Run(const Args& args, base::TimeDelta timeout) {
  calls.push_back(args);
  if (results_.empty()) {
    ADD_FAILURE() << "unexpected container call";
    return {};
  }
  ToolResult next = std::move(results_.front());
  results_.pop_front();
  return next;
}

ToolResult Exited(int code, std::string out = "") {
  ToolResult result;
  result.launched = true;
  result.exit_code = code;
  result.out = std::move(out);
  return result;
}

RuntimeConfig Config(bool manage, std::string engine_base_url = "") {
  RuntimeConfig config;
  config.manage_runtime_stack = manage;
  config.engine_base_url = std::move(engine_base_url);
  return config;
}

// Tauri's activation_only_controls_the_selected_owned_backend
// (bootstrap.rs:308-320).
TEST(MagicanActivationRestart, OnlyTheSelectedOwnedBackendIsManaged) {
  EXPECT_EQ(ManagedBackendFor(Config(false), false), ManagedBackend::kNone);
  EXPECT_EQ(ManagedBackendFor(Config(false), true), ManagedBackend::kNative);
  EXPECT_EQ(ManagedBackendFor(Config(true), true), ManagedBackend::kContainer);
  EXPECT_EQ(ManagedBackendFor(Config(true, "http://127.0.0.1:4000"), true),
            ManagedBackend::kNone);
  EXPECT_EQ(ManagedBackendFor(Config(true, "https://another.example"), true),
            ManagedBackend::kNone);
}

TEST(MagicanActivationRestart, ContainerRuntimeNeedsAConfigAndALocalStack) {
  EXPECT_TRUE(HasContainerRuntime(Config(true), true, std::nullopt));
  EXPECT_FALSE(HasContainerRuntime(Config(true), false, std::nullopt));
  EXPECT_FALSE(HasContainerRuntime(Config(true), true, false));
  EXPECT_TRUE(HasContainerRuntime(Config(false), true, true));
  EXPECT_FALSE(
      HasContainerRuntime(Config(true, "https://e.example"), true, true));
}

TEST(MagicanActivationRestart, NativeEnsuresThenRestarts) {
  // enable, kickstart (ok), then kickstart -k.
  ScriptedLaunchctl launchctl({true, true, true});
  EXPECT_TRUE(RestartForActivation(ManagedBackend::kNative, launchctl, kUid,
                                   base::FilePath(kPlist), nullptr, "magician")
                  .has_value());
  ASSERT_EQ(launchctl.calls.size(), 3u);
  EXPECT_EQ(launchctl.calls[0],
            (Args{"enable", "gui/501/ai.magicbeans.magican.backend"}));
  EXPECT_EQ(launchctl.calls[1],
            (Args{"kickstart", "gui/501/ai.magicbeans.magican.backend"}));
  EXPECT_EQ(launchctl.calls[2],
            (Args{"kickstart", "-k", "gui/501/ai.magicbeans.magican.backend"}));
}

TEST(MagicanActivationRestart, NativeStopsWhenTheServiceCannotStart) {
  // enable, kickstart (fails), bootstrap (fails): no restart follows.
  ScriptedLaunchctl launchctl({true, false, false});
  const base::expected<void, std::string> result =
      RestartForActivation(ManagedBackend::kNative, launchctl, kUid,
                           base::FilePath(kPlist), nullptr, "magician");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(launchctl.calls.size(), 3u);
  for (const Args& call : launchctl.calls) {
    EXPECT_NE(call, (Args{"kickstart", "-k",
                          "gui/501/ai.magicbeans.magican.backend"}));
  }
}

TEST(MagicanActivationRestart, ContainerRestartsTheExistingContainer) {
  ScriptedLaunchctl launchctl({});
  ScriptedCli cli({Exited(0, "running|"), Exited(0), Exited(0)});
  EXPECT_TRUE(RestartForActivation(ManagedBackend::kContainer, launchctl, kUid,
                                   base::FilePath(kPlist), &cli, "magician")
                  .has_value());
  ASSERT_EQ(cli.calls.size(), 3u);
  EXPECT_EQ(cli.calls[1], (Args{"stop", "magician"}));
  EXPECT_EQ(cli.calls[2], (Args{"start", "magician"}));
  EXPECT_TRUE(launchctl.calls.empty());
}

TEST(MagicanActivationRestart, AMissingContainerIsNeverCreated) {
  ScriptedLaunchctl launchctl({});
  ScriptedCli cli({Exited(1)});
  EXPECT_EQ(RestartForActivation(ManagedBackend::kContainer, launchctl, kUid,
                                 base::FilePath(kPlist), &cli, "magician"),
            base::unexpected(std::string(
                "Cannot restart existing container 'magician': NotFound")));
  EXPECT_EQ(cli.calls.size(), 1u);
}

TEST(MagicanActivationRestart, RefusalsChangeNothing) {
  ScriptedLaunchctl launchctl({});
  EXPECT_EQ(RestartForActivation(ManagedBackend::kNone, launchctl, kUid,
                                 base::FilePath(kPlist), nullptr, "magician"),
            base::unexpected(std::string(kActivationNotManaged)));
  EXPECT_EQ(RestartForActivation(ManagedBackend::kContainer, launchctl, kUid,
                                 base::FilePath(kPlist), nullptr, "magician"),
            base::unexpected(std::string(kActivationNoContainerRuntime)));
  EXPECT_TRUE(launchctl.calls.empty());
}

}  // namespace
}  // namespace magican::runtime
