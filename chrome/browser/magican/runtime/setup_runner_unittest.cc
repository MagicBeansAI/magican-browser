// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_runner.h"

#include <initializer_list>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/memory/raw_ref.h"
#include "base/test/bind.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/container_create.h"
#include "chrome/browser/magican/runtime/container_env_file.h"
#include "chrome/browser/magican/runtime/container_runtime.h"
#include "chrome/browser/magican/runtime/host_prerequisites.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/setup_records.h"
#include "chrome/browser/magican/runtime/setup_runner_internal.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;

// Magician's port in the selection: one a non-root bind cannot check
// (EACCES below 1024), as the tests make the probe say.
constexpr uint16_t kPort = 80;
constexpr uint16_t kMagicutorPort = 3003;

// Every prerequisite is installed, so nothing is installed.
class FakeHostTools : public HostTools {
 public:
  FakeHostTools();
  ~FakeHostTools() override;

  bool IsFile(const base::FilePath& path) override { return true; }
  bool IsExecutable(const base::FilePath& path) override { return true; }
  std::optional<std::string> PathEnv() override { return "/usr/bin"; }
  ToolResult InstallFormula(const base::FilePath& brew,
                            std::string_view formula) override {
    ADD_FAILURE() << "setup installs nothing here";
    return ToolResult();
  }
};
FakeHostTools::FakeHostTools() = default;
FakeHostTools::~FakeHostTools() = default;

// The probes: every port free, except those in `unknown`, which no probe
// can check. The tests change `unknown` while the approval runs.
class FakePorts : public PortOps {
 public:
  FakePorts();
  ~FakePorts() override;

  PortConflicts Check(base::span<const ContainerPublish> publishes) override {
    ADD_FAILURE() << "no port is held, so lsof never runs";
    return {};
  }
  std::vector<uint16_t> Free(
      base::span<const PortConflict> conflicts) override {
    ADD_FAILURE() << "setup frees nothing";
    return {};
  }
  std::optional<BlockedPort> FirstNotFree(
      base::span<const ContainerPublish> publishes) override {
    ++preflights;
    if (const std::optional<uint16_t> port = FirstUnknownOf(publishes)) {
      return BlockedPort{.port = *port, .probe = PortProbe::kUnknown};
    }
    return std::nullopt;
  }
  std::optional<uint16_t> FirstUnknown(
      base::span<const ContainerPublish> publishes) override {
    std::vector<uint16_t> ports;
    for (const ContainerPublish& publish : publishes) {
      ports.push_back(publish.host_port);
    }
    checked.push_back(std::move(ports));
    return FirstUnknownOf(publishes);
  }
  PortProbe ProbeLoopback(uint16_t port) override { return PortProbe::kFree; }

  std::set<uint16_t> unknown;
  // The host ports of each FirstUnknown call, in order.
  std::vector<std::vector<uint16_t>> checked;
  int preflights = 0;

 private:
  std::optional<uint16_t> FirstUnknownOf(
      base::span<const ContainerPublish> publishes) const {
    for (const ContainerPublish& publish : publishes) {
      if (unknown.contains(publish.host_port)) {
        return publish.host_port;
      }
    }
    return std::nullopt;
  }
};
FakePorts::FakePorts() = default;
FakePorts::~FakePorts() = default;

ToolResult Exited(int code, std::string out = std::string()) {
  ToolResult result;
  result.launched = true;
  result.exit_code = code;
  result.out = std::move(out);
  return result;
}

// Docker, answering `info`, `image inspect`, stop, rm and run with
// success, and the container's inspect with `inspected`.
class FakeDocker : public ContainerCli {
 public:
  FakeDocker();
  ~FakeDocker() override;

  ContainerTool tool() const override { return ContainerTool::kDocker; }
  ToolResult Run(const Args& args, base::TimeDelta timeout) override {
    calls.push_back(args);
    if (!args.empty() && args.front() == "inspect") {
      return inspected;
    }
    return Exited(0);
  }

  // Whether a call began with `verb`.
  bool Ran(std::string_view verb) const {
    for (const Args& call : calls) {
      if (!call.empty() && call.front() == verb) {
        return true;
      }
    }
    return false;
  }

  // Missing by default.
  ToolResult inspected = Exited(1);
  std::vector<Args> calls;
};
FakeDocker::FakeDocker() = default;
FakeDocker::~FakeDocker() = default;

// Each CLI the approval makes runs through the one FakeDocker.
class ForwardingCli : public ContainerCli {
 public:
  explicit ForwardingCli(ContainerCli& to);
  ~ForwardingCli() override;

  ContainerTool tool() const override { return to_->tool(); }
  ToolResult Run(const Args& args, base::TimeDelta timeout) override {
    return to_->Run(args, timeout);
  }

 private:
  const raw_ref<ContainerCli> to_;
};
ForwardingCli::ForwardingCli(ContainerCli& to) : to_(to) {}
ForwardingCli::~ForwardingCli() = default;

class FakeSetupHost : public ContainerSetupHost {
 public:
  FakeSetupHost();
  ~FakeSetupHost() override;

  HostTools& host_tools() override { return tools; }
  PortOps& ports() override { return port_ops; }
  ContainerTool DetectTool() override { return ContainerTool::kDocker; }
  base::FilePath ToolProgram(ContainerTool tool) override {
    return base::FilePath("/usr/local/bin/docker");
  }
  std::unique_ptr<ContainerCli> MakeCli(
      ContainerTool tool,
      const base::FilePath& program) override {
    EXPECT_EQ(tool, ContainerTool::kDocker);
    return std::make_unique<ForwardingCli>(docker);
  }
  // magician.toml's [api_keys] under the test's home. Then, when asked, the
  // probe can no longer check Magician's port.
  base::expected<ManagedContainerKeys, std::string> ReadKeys(
      const base::FilePath& home) override {
    ++reads;
    base::expected<ManagedContainerKeys, std::string> keys =
        ReadManagedContainerKeys(home);
    if (uncheckable_after_read) {
      port_ops.unknown.insert(kPort);
    }
    return keys;
  }
  // A stage with no keyring args and no env-file. Then, when asked, the
  // probe can no longer check Magician's port.
  base::expected<std::unique_ptr<ContainerCreateStage>, std::string> Stage(
      ContainerCli& cli,
      const base::FilePath& program,
      const RuntimeConfig& config,
      const base::FilePath& home,
      const ManagedContainerKeys& keys) override {
    ++stages;
    if (uncheckable_after_stage) {
      port_ops.unknown.insert(kPort);
    }
    return std::make_unique<ContainerCreateStage>(
        ContainerTool::kDocker,
        ContainerCreateConfigFor(config, ManagedContainerDataDir(config, home)),
        std::vector<std::string>(), nullptr);
  }
  void Pause(base::TimeDelta delay) override { pauses.push_back(delay); }

  FakeHostTools tools;
  FakePorts port_ops;
  FakeDocker docker;
  bool uncheckable_after_read = false;
  bool uncheckable_after_stage = false;
  int reads = 0;
  int stages = 0;
  std::vector<base::TimeDelta> pauses;
};
FakeSetupHost::FakeSetupHost() = default;
FakeSetupHost::~FakeSetupHost() = default;

// Docker's inspect of a running container (kDockerInspectFormat).
ToolResult Running() {
  return Exited(0, "running|ghcr.io/magicbeanbs100x/magician:latest|2026");
}

class MagicanSetupRunnerTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(temp_.CreateUniqueTempDir());
    home_ = temp_.GetPath();
    support_ = SupportDirectory(home_);
    // The owner marker hands setup to the browser.
    const base::FilePath run = support_.Append("run");
    ASSERT_TRUE(base::CreateDirectory(run));
    ASSERT_TRUE(base::SetPosixFilePermissions(run, 0700));
    const base::FilePath marker = run.AppendASCII(kLifecycleOwnerMarker);
    ASSERT_TRUE(base::WriteFile(marker, "browser\n"));
    ASSERT_TRUE(base::SetPosixFilePermissions(marker, 0600));
    ASSERT_TRUE(BrowserOwnsRuntimeLifecycle(support_));

    config_path_ = settings::ConfigPathForHome(home_, "macos");
    ASSERT_FALSE(config_path_.empty());
    onboarding_path_ = OnboardingStatePath(support_);
    facts_.home = home_;
    facts_.config.magician_port = kPort;
    facts_.config.magicutor_port = kMagicutorPort;
    facts_.config_loads = true;
  }

  // approve_setup for the managed container, with a data folder under the
  // test's home.
  ApproveStart Approve(FakeSetupHost& host, bool replace) {
    ApproveSetupArgs args;
    args.selection.placement = SetupPlacement::kManagedContainer;
    args.selection.data_root = home_.Append("MagicianData").value();
    args.replace_existing_container = replace;
    return StartApproveSetupWith(
        args,
        base::BindLambdaForTesting(
            [this](std::string event, base::Value payload) {
              events_.emplace_back(std::move(event), std::move(payload));
            }),
        facts_, host);
  }

  void WriteFileAt(const base::FilePath& path, std::string_view contents) {
    ASSERT_TRUE(base::CreateDirectory(path.DirName()));
    ASSERT_TRUE(base::WriteFile(path, contents));
  }

  std::optional<std::string> Contents(const base::FilePath& path) {
    std::string contents;
    if (!base::ReadFileToString(path, &contents)) {
      return std::nullopt;
    }
    return contents;
  }

  // The last event is Failed with `error`.
  void ExpectFailedWith(const std::string& error) {
    ASSERT_FALSE(events_.empty());
    EXPECT_EQ(events_.back().first, kSetupProgressEvent);
    EXPECT_EQ(events_.back().second, base::Value(SetupFailedValue(error)));
  }

  base::ScopedTempDir temp_;
  base::FilePath home_;
  base::FilePath support_;
  base::FilePath config_path_;
  base::FilePath onboarding_path_;
  RuntimeFacts facts_;
  std::vector<std::pair<std::string, base::Value>> events_;
};

// X3 r6 (C1, 3 Dec 04:30): a port of the selection the probe cannot check
// refuses the approval before magician.toml is saved or onboarding marked
// incomplete, for an install and a replace alike. Nothing else runs.
TEST_F(MagicanSetupRunnerTest, AnUncheckablePortIsRefusedBeforeTheSave) {
  constexpr char kConfig[] = "# Chosen before this approval\n";
  constexpr char kOnboarding[] = "{\"completed\": true}\n";
  for (bool replace : {false, true}) {
    SCOPED_TRACE(replace ? "replace" : "install");
    events_.clear();
    WriteFileAt(config_path_, kConfig);
    WriteFileAt(onboarding_path_, kOnboarding);
    FakeSetupHost host;
    host.docker.inspected = Running();
    host.port_ops.unknown = {kPort};

    const ApproveStart start = Approve(host, replace);

    EXPECT_EQ(start.error, CantCheckPortError(kPort));
    EXPECT_FALSE(start.container);
    EXPECT_EQ(events_.size(), 1u);
    ExpectFailedWith(CantCheckPortError(kPort));
    EXPECT_EQ(Contents(config_path_), std::string(kConfig));
    EXPECT_EQ(Contents(onboarding_path_), std::string(kOnboarding));
    // The selection's ports, once; then nothing.
    EXPECT_EQ(host.port_ops.checked,
              (std::vector<std::vector<uint16_t>>{{kPort, kMagicutorPort}}));
    EXPECT_TRUE(host.docker.calls.empty());
    EXPECT_EQ(host.reads, 0);
    EXPECT_EQ(host.stages, 0);
    EXPECT_TRUE(host.pauses.empty());
    EXPECT_FALSE(base::PathExists(support_.Append("logs")));
  }
}

// An ordinary install and replace through approval: the selection saved,
// the ports checked before the save, before and after the key read, and
// for a replace before the removal; then the pre-flight and `run`.
TEST_F(MagicanSetupRunnerTest, AnInstallAndAReplaceRunThroughApproval) {
  {
    SCOPED_TRACE("install");
    FakeSetupHost host;
    const ApproveStart start = Approve(host, /*replace=*/false);
    EXPECT_FALSE(start.error) << *start.error;
    ASSERT_TRUE(start.container);
    EXPECT_EQ(start.container->name, "magician");
    EXPECT_TRUE(Contents(config_path_));
    EXPECT_TRUE(Contents(onboarding_path_));
    EXPECT_EQ(host.port_ops.checked.size(), 3u);
    EXPECT_EQ(host.port_ops.preflights, 1);
    EXPECT_EQ(host.reads, 1);
    EXPECT_EQ(host.stages, 1);
    EXPECT_FALSE(host.docker.Ran("stop"));
    EXPECT_FALSE(host.docker.Ran("rm"));
    EXPECT_TRUE(host.docker.Ran("run"));
    EXPECT_TRUE(host.pauses.empty());
  }
  {
    SCOPED_TRACE("replace");
    FakeSetupHost host;
    host.docker.inspected = Running();
    const ApproveStart start = Approve(host, /*replace=*/true);
    EXPECT_FALSE(start.error) << *start.error;
    ASSERT_TRUE(start.container);
    EXPECT_EQ(host.port_ops.checked.size(), 4u);
    EXPECT_EQ(host.port_ops.preflights, 1);
    EXPECT_EQ(host.reads, 1);
    EXPECT_EQ(host.stages, 1);
    EXPECT_TRUE(host.docker.Ran("stop"));
    EXPECT_TRUE(host.docker.Ran("rm"));
    EXPECT_TRUE(host.docker.Ran("run"));
    EXPECT_EQ(host.pauses,
              (std::vector<base::TimeDelta>{base::Milliseconds(500)}));
  }
}

// A port that cannot be checked by the end of the key read is refused
// before the stage: nothing is staged, stopped, removed or run.
TEST_F(MagicanSetupRunnerTest, APortThatTurnsUncheckableDuringTheKeyRead) {
  for (bool replace : {false, true}) {
    SCOPED_TRACE(replace ? "replace" : "install");
    events_.clear();
    FakeSetupHost host;
    if (replace) {
      host.docker.inspected = Running();
    }
    host.uncheckable_after_read = true;

    const ApproveStart start = Approve(host, replace);

    EXPECT_EQ(start.error, CantCheckPortError(kPort));
    EXPECT_FALSE(start.container);
    ExpectFailedWith(CantCheckPortError(kPort));
    // Before the save, before the read and after it.
    EXPECT_EQ(host.port_ops.checked.size(), 3u);
    EXPECT_EQ(host.reads, 1);
    EXPECT_EQ(host.stages, 0);
    EXPECT_EQ(host.port_ops.preflights, 0);
    EXPECT_FALSE(host.docker.Ran("stop"));
    EXPECT_FALSE(host.docker.Ran("rm"));
    EXPECT_FALSE(host.docker.Ran("run"));
    EXPECT_TRUE(host.pauses.empty());
  }
}

// A port that cannot be checked by the end of the stage: a replace is
// refused before the stop and removal, so the old container stays; an
// install is refused by its pre-flight, before `run`.
TEST_F(MagicanSetupRunnerTest, APortThatTurnsUncheckableDuringTheStage) {
  {
    SCOPED_TRACE("replace");
    events_.clear();
    FakeSetupHost host;
    host.docker.inspected = Running();
    host.uncheckable_after_stage = true;
    const ApproveStart start = Approve(host, /*replace=*/true);
    EXPECT_EQ(start.error, CantCheckPortError(kPort));
    ExpectFailedWith(CantCheckPortError(kPort));
    EXPECT_EQ(host.port_ops.checked.size(), 4u);
    EXPECT_EQ(host.stages, 1);
    EXPECT_EQ(host.port_ops.preflights, 0);
    EXPECT_FALSE(host.docker.Ran("stop"));
    EXPECT_FALSE(host.docker.Ran("rm"));
    EXPECT_FALSE(host.docker.Ran("run"));
    EXPECT_TRUE(host.pauses.empty());
  }
  {
    SCOPED_TRACE("install");
    events_.clear();
    FakeSetupHost host;
    host.uncheckable_after_stage = true;
    const ApproveStart start = Approve(host, /*replace=*/false);
    EXPECT_EQ(start.error, CantCheckPortError(kPort));
    ExpectFailedWith(CantCheckPortError(kPort));
    EXPECT_EQ(host.port_ops.checked.size(), 3u);
    EXPECT_EQ(host.stages, 1);
    EXPECT_EQ(host.port_ops.preflights, 1);
    EXPECT_FALSE(host.docker.Ran("run"));
  }
}

}  // namespace
}  // namespace magican::runtime
