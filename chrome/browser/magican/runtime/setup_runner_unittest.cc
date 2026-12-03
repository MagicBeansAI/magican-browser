// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/setup_runner.h"

#include <initializer_list>
#include <map>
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
#include "base/functional/callback.h"
#include "base/json/json_reader.h"
#include "base/memory/raw_ref.h"
#include "base/strings/strcat.h"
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
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/setup_plan.h"
#include "chrome/browser/magican/runtime/setup_records.h"
#include "chrome/browser/magican/runtime/setup_runner_internal.h"
#include "chrome/browser/magican/runtime/tool_runner.h"
#include "chrome/browser/magican/settings/settings_document.h"
#include "chrome/browser/magican/settings/settings_store.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;
// magician.toml and onboarding.json, each absent or its contents.
using Files = std::pair<std::optional<std::string>, std::optional<std::string>>;

// The two files as a selection made before the approval left them.
constexpr char kConfigBefore[] = "# Chosen before this approval\n";
constexpr char kOnboardingBefore[] = "{\"completed\": true}\n";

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
// can check, and those in `held`, which another app holds (named by no
// holder). The tests change `unknown` while the approval runs.
class FakePorts : public PortOps {
 public:
  FakePorts();
  ~FakePorts() override;

  PortConflicts Check(base::span<const ContainerPublish> publishes) override {
    EXPECT_FALSE(held.empty()) << "no port is held, so lsof never runs";
    PortConflicts conflicts;
    for (const ContainerPublish& publish : publishes) {
      if (held.contains(publish.host_port)) {
        conflicts.emplace_back(publish.host_port, std::vector<PortHolder>());
      }
    }
    return conflicts;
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
    for (const ContainerPublish& publish : publishes) {
      if (held.contains(publish.host_port)) {
        return BlockedPort{.port = publish.host_port,
                           .probe = PortProbe::kHeld};
      }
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
    checked_publishes.emplace_back(publishes.begin(), publishes.end());
    return FirstUnknownOf(publishes);
  }
  // `loopback`'s answer for the port, kFree by default (compose plan S-7).
  PortProbe ProbeLoopback(uint16_t port) override {
    loopback_probed.push_back(port);
    const auto found = loopback.find(port);
    return found == loopback.end() ? PortProbe::kFree : found->second;
  }

  std::set<uint16_t> unknown;
  std::set<uint16_t> held;
  std::map<uint16_t, PortProbe> loopback;
  // The host ports of each FirstUnknown call, in order.
  std::vector<std::vector<uint16_t>> checked;
  // The same calls' publishes, with their addresses.
  std::vector<std::vector<ContainerPublish>> checked_publishes;
  // Each ProbeLoopback call's port, in order.
  std::vector<uint16_t> loopback_probed;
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

// Docker, answering `info`, `image inspect`, pull, stop, rm and run with
// success unless told otherwise, and the container's inspect with
// `inspected`, which a removal turns to missing. `on_call` runs before
// each call is answered.
class FakeDocker : public ContainerCli {
 public:
  FakeDocker();
  ~FakeDocker() override;

  ContainerTool tool() const override { return ContainerTool::kDocker; }
  ToolResult Run(const Args& args, base::TimeDelta timeout) override {
    calls.push_back(args);
    if (on_call) {
      on_call.Run();
    }
    const std::string_view verb =
        args.empty() ? std::string_view() : std::string_view(args.front());
    // The published ports (PublishedPortsArgs) and the /data mount
    // (ShareDataMountRefusal) of the LAN gate, when the test sets them.
    if (ports_inspected && args.size() == 4 && verb == "inspect" &&
        args[2] == "{{json .NetworkSettings.Ports}}") {
      return *ports_inspected;
    }
    if (mounts_inspected && args.size() == 5 && verb == "container" &&
        args[1] == "inspect" && args[3] == "{{json .Mounts}}") {
      return *mounts_inspected;
    }
    if (verb == "inspect") {
      return inspected;
    }
    if (verb == "image" && image_missing) {
      return Exited(1);
    }
    if ((verb == "pull" && fail_pull) || (verb == "run" && fail_run)) {
      return Exited(1);
    }
    if (verb == "rm") {
      inspected = Exited(1);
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
  // Unset: the ports inspect is answered with `inspected`, and the mounts
  // inspect as any other call.
  std::optional<ToolResult> ports_inspected;
  std::optional<ToolResult> mounts_inspected;
  // `image inspect` finds no image, so setup pulls it.
  bool image_missing = false;
  bool fail_pull = false;
  bool fail_run = false;
  base::RepeatingClosure on_call;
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
  // magician.toml's [api_keys] under the test's home, or `read_error`. Then,
  // when asked, the probe can no longer check Magician's port.
  base::expected<ManagedContainerKeys, std::string> ReadKeys(
      const base::FilePath& home) override {
    ++reads;
    if (read_error) {
      return base::unexpected(*read_error);
    }
    base::expected<ManagedContainerKeys, std::string> keys =
        ReadManagedContainerKeys(home);
    if (uncheckable_after_read) {
      port_ops.unknown.insert(kPort);
    }
    return keys;
  }
  // A stage with no keyring args and no env-file, or `stage_error`. Then,
  // when asked, the probe can no longer check Magician's port.
  base::expected<std::unique_ptr<ContainerCreateStage>, std::string> Stage(
      ContainerCli& cli,
      const base::FilePath& program,
      const RuntimeConfig& config,
      const base::FilePath& home,
      const ManagedContainerKeys& keys) override {
    ++stages;
    if (stage_error) {
      return base::unexpected(*stage_error);
    }
    if (uncheckable_after_stage) {
      port_ops.unknown.insert(kPort);
    }
    return std::make_unique<ContainerCreateStage>(
        ContainerTool::kDocker,
        ContainerCreateConfigFor(config, ManagedContainerDataDir(config, home)),
        std::vector<std::string>(), nullptr);
  }
  void Pause(base::TimeDelta delay) override { pauses.push_back(delay); }
  // The LAN opt-in's owner read. Without `owner_reply` it fails the test:
  // a selection without expose_lan never reads the owner.
  const CredentialBroker& broker() override { return broker_; }

  FakeHostTools tools;
  FakePorts port_ops;
  FakeDocker docker;
  bool uncheckable_after_read = false;
  bool uncheckable_after_stage = false;
  std::optional<std::string> read_error;
  std::optional<std::string> stage_error;
  int reads = 0;
  int stages = 0;
  std::vector<base::TimeDelta> pauses;
  // The broker's reply to the owner read, and how often it ran.
  std::optional<std::string> owner_reply;
  int broker_runs = 0;

 private:
  CredentialBroker broker_;
};
FakeSetupHost::FakeSetupHost()
    : broker_(base::BindLambdaForTesting(
          [this](std::string payload) -> std::optional<std::string> {
            ++broker_runs;
            if (!owner_reply) {
              ADD_FAILURE() << "no LAN share, so no owner read";
              return std::nullopt;
            }
            return owner_reply;
          })) {}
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
              files_at_event_.push_back(OnDisk());
            }),
        facts_, host);
  }

  // approve_setup asking to share Magician on the network (expose_lan) for
  // the running managed container, on the data folder it already uses
  // unless `data_root` says otherwise (compose plan S-2 and S-10).
  ApproveStart ApproveLan(FakeSetupHost& host,
                          bool replace,
                          std::optional<std::string> data_root = std::nullopt) {
    ApproveSetupArgs args;
    args.selection.placement = SetupPlacement::kManagedContainer;
    args.selection.data_root =
        data_root.value_or(home_.Append("MagicianData").value());
    args.selection.expose_lan = true;
    args.replace_existing_container = replace;
    return StartApproveSetupWith(
        args,
        base::BindLambdaForTesting(
            [this](std::string event, base::Value payload) {
              events_.emplace_back(std::move(event), std::move(payload));
              files_at_event_.push_back(OnDisk());
            }),
        facts_, host);
  }

  // The running managed container this Mac's setup installed, on the data
  // folder <home>/MagicianData, which exists and which its /data mounts
  // (`mounted`, the folder by default), with both ports published on
  // 127.0.0.1 unless `ports` says otherwise.
  void RunningSharedContainer(
      FakeSetupHost& host,
      std::optional<base::FilePath> mounted = std::nullopt,
      std::optional<std::string> ports = std::nullopt) {
    const base::FilePath data = home_.Append("MagicianData");
    ASSERT_TRUE(base::CreateDirectory(data));
    facts_.config.manage_runtime_stack = true;
    facts_.config.runtime_root = data.value();
    host.docker.inspected = Running();
    const base::FilePath source =
        mounted.value_or(base::MakeAbsoluteFilePath(data));
    host.docker.mounts_inspected =
        Exited(0, base::StrCat({"[{\"Type\":\"bind\",\"Source\":\"",
                                source.value(),
                                "\",\"Destination\":\"/data\"}]"}));
    host.docker.ports_inspected = Exited(
        0, ports.value_or("{\"3002/tcp\":[{\"HostIp\":\"127.0.0.1\","
                          "\"HostPort\":\"80\"}],\"3003/tcp\":[{\"HostIp\":"
                          "\"127.0.0.1\",\"HostPort\":\"3003\"}]}"));
  }

  // magician.toml and onboarding.json as they are now.
  Files OnDisk() {
    return {Contents(config_path_), Contents(onboarding_path_)};
  }

  // Both files as a selection was made before this approval.
  void WriteSelectionBefore() {
    WriteFileAt(config_path_, kConfigBefore);
    WriteFileAt(onboarding_path_, kOnboardingBefore);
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

  // The last event is Failed with `error`, whatever its message.
  void ExpectFailedWithError(const std::string& error) {
    ASSERT_FALSE(events_.empty());
    EXPECT_EQ(events_.back().first, kSetupProgressEvent);
    ASSERT_TRUE(events_.back().second.is_dict());
    const base::DictValue* step =
        events_.back().second.GetDict().FindDict("step");
    ASSERT_TRUE(step);
    const std::string* failed = step->FindString("Failed");
    ASSERT_TRUE(failed);
    EXPECT_EQ(*failed, error);
  }

  base::ScopedTempDir temp_;
  base::FilePath home_;
  base::FilePath support_;
  base::FilePath config_path_;
  base::FilePath onboarding_path_;
  RuntimeFacts facts_;
  std::vector<std::pair<std::string, base::Value>> events_;
  // OnDisk() as each event was sent.
  std::vector<Files> files_at_event_;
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
// the ports checked before anything runs, before and after the key read,
// and for a replace before the removal; then the pre-flight and `run`.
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
    WriteSelectionBefore();

    const ApproveStart start = Approve(host, replace);

    EXPECT_EQ(start.error, CantCheckPortError(kPort));
    EXPECT_FALSE(start.container);
    ExpectFailedWith(CantCheckPortError(kPort));
    EXPECT_EQ(OnDisk(), Files(kConfigBefore, kOnboardingBefore));
    // Before anything runs, before the read and after it.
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

// C1, 3 Dec 05:40: a refusal or failure at any step of the install leaves
// magician.toml and onboarding.json byte for byte as they were, at every
// event and at the end, for an install and a replace alike. A replace's
// held port and failed `run` come after its removal: the old container is
// gone and the old magician.toml stays (the residual of saving only at
// the end).
TEST_F(MagicanSetupRunnerTest, ARefusalAtAnyStepLeavesTheSelectionUnsaved) {
  enum class Step { kPull, kKeyRead, kStage, kHeldPort, kRun };
  constexpr char kReadError[] = "Could not read the API keys";
  constexpr char kStageError[] = "The keyring refused";
  for (Step step : {Step::kPull, Step::kKeyRead, Step::kStage, Step::kHeldPort,
                    Step::kRun}) {
    for (bool replace : {false, true}) {
      SCOPED_TRACE(testing::Message() << "step " << static_cast<int>(step)
                                      << (replace ? ", replace" : ", install"));
      events_.clear();
      files_at_event_.clear();
      WriteSelectionBefore();
      const Files before = OnDisk();
      FakeSetupHost host;
      if (replace) {
        host.docker.inspected = Running();
      }
      std::optional<std::string> error;
      switch (step) {
        case Step::kPull:
          host.docker.image_missing = true;
          host.docker.fail_pull = true;
          break;
        case Step::kKeyRead:
          host.read_error = kReadError;
          error = kReadError;
          break;
        case Step::kStage:
          host.stage_error = kStageError;
          error = kStageError;
          break;
        case Step::kHeldPort:
          host.port_ops.held = {kMagicutorPort};
          error = PortInUseError(kMagicutorPort, std::nullopt);
          break;
        case Step::kRun:
          host.docker.fail_run = true;
          break;
      }

      const ApproveStart start = Approve(host, replace);

      ASSERT_TRUE(start.error);
      if (error) {
        EXPECT_EQ(*start.error, *error);
      }
      EXPECT_FALSE(start.container);
      ExpectFailedWithError(*start.error);
      EXPECT_EQ(OnDisk(), before);
      for (const Files& seen : files_at_event_) {
        EXPECT_EQ(seen, before);
      }
      EXPECT_EQ(host.docker.Ran("pull"), step == Step::kPull);
      EXPECT_EQ(host.docker.Ran("rm"),
                replace && (step == Step::kHeldPort || step == Step::kRun));
      EXPECT_EQ(host.docker.Ran("run"), step == Step::kRun);
    }
  }
}

// C1, 3 Dec 06:10 (Opus r2 I-1): an approval that moves the data folder
// and whose image pull fails, offline, leaves magician.toml and
// onboarding.json byte for byte as they were, so magician.toml still names
// the folder the running container mounts, and nothing of the container
// is touched.
TEST_F(MagicanSetupRunnerTest, AnOfflinePullAfterADataFolderMoveSavesNothing) {
  const std::string old_root = home_.Append("MagicianNotes").value();
  const std::string config =
      base::StrCat({"[general]\nruntime_root = \"", old_root,
                    "\"\nmanage_runtime_stack = true\n"});
  for (bool replace : {false, true}) {
    SCOPED_TRACE(replace ? "replace" : "install");
    events_.clear();
    files_at_event_.clear();
    WriteFileAt(config_path_, config);
    WriteFileAt(onboarding_path_, kOnboardingBefore);
    const Files before = OnDisk();
    facts_.config = ParseRuntimeConfig(config);
    facts_.config.magician_port = kPort;
    facts_.config.magicutor_port = kMagicutorPort;
    ASSERT_EQ(facts_.config.runtime_root, old_root);
    FakeSetupHost host;
    if (replace) {
      host.docker.inspected = Running();
    }
    host.docker.image_missing = true;
    host.docker.fail_pull = true;

    // Approve selects <home>/MagicianData: a move.
    const ApproveStart start = Approve(host, replace);

    ASSERT_TRUE(start.error);
    EXPECT_FALSE(start.container);
    ExpectFailedWithError(*start.error);
    EXPECT_EQ(OnDisk(), before);
    for (const Files& seen : files_at_event_) {
      EXPECT_EQ(seen, before);
    }
    ASSERT_TRUE(OnDisk().first);
    EXPECT_EQ(ParseRuntimeConfig(*OnDisk().first).runtime_root, old_root);
    EXPECT_TRUE(host.docker.Ran("pull"));
    EXPECT_EQ(host.reads, 0);
    EXPECT_EQ(host.stages, 0);
    EXPECT_FALSE(host.docker.Ran("stop"));
    EXPECT_FALSE(host.docker.Ran("rm"));
    EXPECT_FALSE(host.docker.Ran("run"));
  }
}

// The selection is saved once, after the last step that can refuse: both
// files are as they were at every container command, `run` included, and
// at every event but the last. The last, the health wait's progress, comes
// after the save: magician.toml holds the selection and onboarding.json is
// marked incomplete.
TEST_F(MagicanSetupRunnerTest, ASuccessSavesTheSelectionOnceAtTheEnd) {
  for (bool replace : {false, true}) {
    SCOPED_TRACE(replace ? "replace" : "install");
    events_.clear();
    files_at_event_.clear();
    WriteSelectionBefore();
    const Files before = OnDisk();
    FakeSetupHost host;
    if (replace) {
      host.docker.inspected = Running();
    }
    std::vector<Files> files_at_call;
    host.docker.on_call = base::BindLambdaForTesting(
        [this, &files_at_call] { files_at_call.push_back(OnDisk()); });

    const ApproveStart start = Approve(host, replace);

    ASSERT_FALSE(start.error) << *start.error;
    ASSERT_TRUE(start.container);
    EXPECT_TRUE(host.docker.Ran("run"));
    EXPECT_EQ(host.docker.Ran("rm"), replace);
    EXPECT_EQ(files_at_call.size(), host.docker.calls.size());
    for (const Files& seen : files_at_call) {
      EXPECT_EQ(seen, before);
    }
    ASSERT_FALSE(events_.empty());
    ASSERT_EQ(files_at_event_.size(), events_.size());
    EXPECT_EQ(events_.back().first, kSetupProgressEvent);
    EXPECT_EQ(events_.back().second,
              base::Value(SetupProgressValue(
                  SetupStep::kWaitingForHealth, 0.85,
                  "Waiting for the backend to become healthy...")));
    const Files after = files_at_event_.back();
    files_at_event_.pop_back();
    for (const Files& seen : files_at_event_) {
      EXPECT_EQ(seen, before);
    }
    EXPECT_EQ(OnDisk(), after);

    ASSERT_TRUE(after.first);
    EXPECT_NE(after.first, before.first);
    const RuntimeConfig saved = ParseRuntimeConfig(*after.first);
    EXPECT_EQ(saved.runtime_root, home_.Append("MagicianData").value());
    EXPECT_TRUE(saved.manage_runtime_stack);
    ASSERT_TRUE(after.second);
    const std::optional<base::DictValue> onboarding =
        base::JSONReader::ReadDict(*after.second, base::JSON_PARSE_RFC);
    ASSERT_TRUE(onboarding);
    EXPECT_EQ(onboarding->FindBool("completed"), std::optional<bool>(false));
    EXPECT_EQ(onboarding->FindBool("setup_started"), std::optional<bool>(true));
  }
}

// The save's own refusals come before anything runs: a magician.toml the
// band-1 writer would refuse, or an onboarding.json that does not parse,
// refuses the approval with its save's text and no Failed, as when the
// save came first. No container command, key read, stage or data folder,
// and both files stay as they were.
TEST_F(MagicanSetupRunnerTest, TheSavesOwnRefusalsComeBeforeAnythingRuns) {
  const auto expect_refused = [this](std::string_view config,
                                     std::string_view onboarding,
                                     const std::string& error) {
    events_.clear();
    WriteFileAt(config_path_, config);
    WriteFileAt(onboarding_path_, onboarding);
    const Files before = OnDisk();
    FakeSetupHost host;

    const ApproveStart start = Approve(host, /*replace=*/false);

    EXPECT_EQ(start.error, error);
    EXPECT_FALSE(start.container);
    EXPECT_TRUE(events_.empty());
    EXPECT_EQ(OnDisk(), before);
    // Only the probe before anything runs.
    EXPECT_EQ(host.port_ops.checked.size(), 1u);
    EXPECT_TRUE(host.docker.calls.empty());
    EXPECT_EQ(host.reads, 0);
    EXPECT_EQ(host.stages, 0);
    EXPECT_FALSE(base::PathExists(support_.Append("logs")));
  };
  {
    SCOPED_TRACE("magician.toml");
    // An inline table already defines [general], which the save edits.
    expect_refused("general = { prevent_sleep = true }\n", kOnboardingBefore,
                   base::StrCat({"Could not save magician.toml: ",
                                 settings::DocumentErrorText(
                                     settings::DocumentError::kMalformed)}));
  }
  {
    SCOPED_TRACE("onboarding.json");
    expect_refused(kConfigBefore, "{not json",
                   "Failed to parse onboarding choices");
  }
}

// The owner changes while the install runs (the marker is gone by the end
// of `run`): the save at the end refuses with Failed and the fixed text
// that says the backend started (self txn r1 m1), the install is dropped,
// and both files stay as they were.
TEST_F(MagicanSetupRunnerTest, AnOwnerLostDuringTheInstallSavesNothing) {
  WriteSelectionBefore();
  const Files before = OnDisk();
  FakeSetupHost host;
  host.docker.on_call = base::BindLambdaForTesting([this, &host] {
    if (host.docker.calls.back().front() == "run") {
      ASSERT_TRUE(base::DeleteFile(
          support_.Append("run").AppendASCII(kLifecycleOwnerMarker)));
    }
  });

  const ApproveStart start = Approve(host, /*replace=*/false);

  EXPECT_EQ(start.error, kSetupSaveFailedText);
  EXPECT_FALSE(start.container);
  ExpectFailedWith(kSetupSaveFailedText);
  EXPECT_TRUE(host.docker.Ran("run"));
  EXPECT_EQ(OnDisk(), before);
}

// The owner changes after the container's inspect, during the key read and
// the stage (self txn r1 m2): a replace is refused right before the stop
// and removal, so the old container stays; an install right before `run`.
// Both with Failed and the owner text, and both files as they were.
TEST_F(MagicanSetupRunnerTest, AnOwnerLostBeforeTheReplaceTouchesNothing) {
  for (bool replace : {true, false}) {
    SCOPED_TRACE(replace ? "replace" : "install");
    events_.clear();
    WriteSelectionBefore();
    const Files before = OnDisk();
    const base::FilePath marker =
        support_.Append("run").AppendASCII(kLifecycleOwnerMarker);
    ASSERT_TRUE(base::WriteFile(marker, "browser\n"));
    ASSERT_TRUE(base::SetPosixFilePermissions(marker, 0600));
    FakeSetupHost host;
    if (replace) {
      host.docker.inspected = Running();
    }
    host.docker.on_call = base::BindLambdaForTesting([&host, &marker] {
      if (host.docker.calls.back().front() == "inspect") {
        ASSERT_TRUE(base::DeleteFile(marker));
      }
    });

    const ApproveStart start = Approve(host, replace);

    EXPECT_EQ(start.error, kNotOwnerText);
    EXPECT_FALSE(start.container);
    ExpectFailedWith(kNotOwnerText);
    EXPECT_EQ(OnDisk(), before);
    EXPECT_EQ(host.reads, 1);
    EXPECT_EQ(host.stages, 1);
    EXPECT_FALSE(host.docker.Ran("stop"));
    EXPECT_FALSE(host.docker.Ran("rm"));
    EXPECT_FALSE(host.docker.Ran("run"));
    EXPECT_TRUE(host.pauses.empty());
    // An install reaches its pre-flight; a replace stops before it.
    EXPECT_EQ(host.port_ops.preflights, replace ? 0 : 1);
  }
}

// magician.toml turns into one the writer refuses while `run` runs (another
// writer, say): the save at the end fails with the same fixed text, with
// nothing of the save's own error, and onboarding.json stays as it was.
TEST_F(MagicanSetupRunnerTest, ALateSaveFailureSaysTheBackendStarted) {
  static constexpr char kRefused[] = "general = { prevent_sleep = true }\n";
  WriteSelectionBefore();
  FakeSetupHost host;
  host.docker.on_call = base::BindLambdaForTesting([this, &host] {
    if (host.docker.calls.back().front() == "run") {
      WriteFileAt(config_path_, kRefused);
    }
  });

  const ApproveStart start = Approve(host, /*replace=*/false);

  EXPECT_EQ(start.error, kSetupSaveFailedText);
  EXPECT_FALSE(start.container);
  ExpectFailedWith(kSetupSaveFailedText);
  EXPECT_TRUE(host.docker.Ran("run"));
  EXPECT_EQ(OnDisk(), Files(kRefused, kOnboardingBefore));
}


// The owner read's broker reply for the installation owner: a 2xx whose
// body has device_reach (setup_plan.h LanOwnerReadSucceeded).
constexpr char kOwnerReply[] =
    "{\"ok\":true,\"status\":200,"
    "\"body\":\"{\\\"device_reach\\\":{\\\"lan_enabled\\\":false}}\"}";

// Compose plan S-2 test 1: a share with no running container is A's policy
// refusal, before any port probe and without the owner read. Nothing saved.
TEST_F(MagicanSetupRunnerTest, ALanShareWithNoRunningContainerIsRefused) {
  WriteSelectionBefore();
  FakeSetupHost host;
  RunningSharedContainer(host);
  host.docker.inspected = Exited(1);

  const ApproveStart start = ApproveLan(host, /*replace=*/true);

  EXPECT_EQ(start.error, std::string(kLanNeedsInstalledServerText));
  EXPECT_FALSE(start.container);
  EXPECT_TRUE(events_.empty());
  EXPECT_EQ(OnDisk(), Files(kConfigBefore, kOnboardingBefore));
  EXPECT_TRUE(host.port_ops.checked.empty());
  EXPECT_EQ(host.broker_runs, 0);
  EXPECT_FALSE(host.docker.Ran("run"));
}

// S-2 test 2: the owner read answers 401. Refused with A's text, nothing
// saved, and no port probe after it.
TEST_F(MagicanSetupRunnerTest, ALanShareWithoutTheOwnerIsRefused) {
  WriteSelectionBefore();
  FakeSetupHost host;
  RunningSharedContainer(host);
  host.owner_reply = "{\"ok\":true,\"status\":401}";

  const ApproveStart start = ApproveLan(host, /*replace=*/true);

  EXPECT_EQ(start.error, std::string(kLanNeedsOwnerText));
  EXPECT_FALSE(start.container);
  EXPECT_EQ(host.broker_runs, 1);
  EXPECT_EQ(OnDisk(), Files(kConfigBefore, kOnboardingBefore));
  EXPECT_TRUE(host.port_ops.checked.empty());
  EXPECT_FALSE(host.docker.Ran("stop"));
  EXPECT_FALSE(host.docker.Ran("run"));
}

// S-2 test 3 (N-5): Magician's port published on every interface only, and
// 127.0.0.1 unknown, then held by another app. Refused before the owner
// read, so no bearer goes to 127.0.0.1. Nothing saved.
TEST_F(MagicanSetupRunnerTest, ALanShareChecksLoopbackBeforeTheOwnerRead) {
  constexpr char kWildcardOnly[] =
      "{\"3002/tcp\":[{\"HostIp\":\"0.0.0.0\",\"HostPort\":\"80\"}],"
      "\"3003/tcp\":[{\"HostIp\":\"127.0.0.1\",\"HostPort\":\"3003\"}]}";
  for (PortProbe probe : {PortProbe::kUnknown, PortProbe::kHeld}) {
    SCOPED_TRACE(probe == PortProbe::kUnknown ? "unknown" : "held");
    events_.clear();
    WriteSelectionBefore();
    FakeSetupHost host;
    RunningSharedContainer(host, std::nullopt, kWildcardOnly);
    host.port_ops.loopback[kPort] = probe;

    const ApproveStart start = ApproveLan(host, /*replace=*/true);

    EXPECT_EQ(start.error, probe == PortProbe::kUnknown
                               ? CantCheckPortError(kPort)
                               : LoopbackTakenWhileSharedError(kPort));
    EXPECT_EQ(host.port_ops.loopback_probed, std::vector<uint16_t>{kPort});
    EXPECT_EQ(host.broker_runs, 0);
    EXPECT_EQ(OnDisk(), Files(kConfigBefore, kOnboardingBefore));
    EXPECT_TRUE(host.port_ops.checked.empty());
    EXPECT_FALSE(host.docker.Ran("run"));
  }
}

// S-2 tests 4 and 5: the owner read proves the owner. The probe before the
// save checks the shared publishes, Magician's on every interface, and the
// opt-in on the same data folder is saved.
TEST_F(MagicanSetupRunnerTest, AnOwnersLanShareIsProbedSharedAndSaved) {
  FakeSetupHost host;
  RunningSharedContainer(host);
  host.owner_reply = kOwnerReply;

  const ApproveStart start = ApproveLan(host, /*replace=*/true);

  EXPECT_FALSE(start.error) << *start.error;
  ASSERT_TRUE(start.container);
  EXPECT_EQ(host.broker_runs, 1);
  ASSERT_FALSE(host.port_ops.checked_publishes.empty());
  const std::vector<ContainerPublish>& first =
      host.port_ops.checked_publishes.front();
  ASSERT_EQ(first.size(), 2u);
  EXPECT_EQ(first[0].host_port, kPort);
  EXPECT_EQ(first[0].address, PublishAddress::kAllInterfaces);
  EXPECT_EQ(first[1].address, PublishAddress::kLoopback);
  const std::optional<std::string> saved = Contents(config_path_);
  ASSERT_TRUE(saved);
  EXPECT_TRUE(ParseRuntimeConfig(*saved).expose_lan);
}

// S-2 test 5, the other half: a share asked together with a new data
// folder is a new, ownerless server. Refused with A's text (Opus r2 I-2:
// refused, never dropped), without the owner read, and nothing saved.
TEST_F(MagicanSetupRunnerTest, ALanShareOntoANewDataFolderIsRefused) {
  WriteSelectionBefore();
  FakeSetupHost host;
  RunningSharedContainer(host);

  const ApproveStart start = ApproveLan(
      host, /*replace=*/true, home_.Append("OtherMagicianData").value());

  EXPECT_EQ(start.error, std::string(kLanNewDataFolderText));
  EXPECT_EQ(host.broker_runs, 0);
  EXPECT_TRUE(host.port_ops.checked.empty());
  EXPECT_TRUE(host.docker.calls.empty());
  EXPECT_EQ(OnDisk(), Files(kConfigBefore, kOnboardingBefore));
}

// S-10 at approval (C1, 3 Dec 06:10): the running container mounts another
// folder at /data. Refused with the one fixed text before the owner read:
// no broker, no port probe, no container command after the status and
// mount inspects, and both files unchanged.
TEST_F(MagicanSetupRunnerTest, ALanShareOfAnotherMountedFolderIsRefused) {
  WriteSelectionBefore();
  FakeSetupHost host;
  const base::FilePath other = home_.Append("Elsewhere");
  ASSERT_TRUE(base::CreateDirectory(other));
  RunningSharedContainer(host, base::MakeAbsoluteFilePath(other));

  const ApproveStart start = ApproveLan(host, /*replace=*/true);

  EXPECT_EQ(start.error, std::string(kShareDataMountRefusalText));
  EXPECT_FALSE(start.container);
  EXPECT_EQ(host.broker_runs, 0);
  EXPECT_TRUE(host.port_ops.checked.empty());
  EXPECT_TRUE(host.port_ops.loopback_probed.empty());
  ASSERT_EQ(host.docker.calls.size(), 2u);
  EXPECT_EQ(host.docker.calls[0].front(), "inspect");
  EXPECT_EQ(host.docker.calls[1].front(), "container");
  EXPECT_EQ(OnDisk(), Files(kConfigBefore, kOnboardingBefore));
}

// C1, 3 Dec 11:05: a running record that publishes other ports, or cannot
// be read, refuses the approval before the owner read with the restart
// advice, which is not circular here: only recreate_loopback and
// restart_with_new_config name C1's way out (C2 swap r1 I-1).
TEST_F(MagicanSetupRunnerTest, ALanShareOnOtherPortsKeepsTheRestartAdvice) {
  constexpr char kOtherPorts[] =
      "{\"3002/tcp\":[{\"HostIp\":\"0.0.0.0\",\"HostPort\":\"4002\"}],"
      "\"3003/tcp\":[{\"HostIp\":\"127.0.0.1\",\"HostPort\":\"3003\"}]}";
  for (const bool unreadable : {false, true}) {
    SCOPED_TRACE(unreadable ? "unreadable" : "other ports");
    events_.clear();
    WriteSelectionBefore();
    FakeSetupHost host;
    RunningSharedContainer(host, std::nullopt, kOtherPorts);
    if (unreadable) {
      host.docker.ports_inspected = Exited(1);
    }

    const ApproveStart start = ApproveLan(host, /*replace=*/true);

    EXPECT_EQ(start.error, unreadable
                               ? std::string(kRunningPortsUnreadableError)
                               : std::string(kRunningWithOtherPortsError));
    EXPECT_FALSE(start.container);
    EXPECT_EQ(host.broker_runs, 0);
    EXPECT_TRUE(host.port_ops.loopback_probed.empty());
    EXPECT_TRUE(host.port_ops.checked.empty());
    EXPECT_FALSE(host.docker.Ran("stop"));
    EXPECT_FALSE(host.docker.Ran("run"));
    EXPECT_EQ(OnDisk(), Files(kConfigBefore, kOnboardingBefore));
  }
}

}  // namespace
}  // namespace magican::runtime
