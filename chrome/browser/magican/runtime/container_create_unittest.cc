// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_create.h"

#include <fcntl.h>

#include <algorithm>
#include <array>
#include <deque>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/files/scoped_temp_dir.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/test/task_environment.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/container_api_keys.h"
#include "chrome/browser/magican/runtime/container_api_keys_test_access.h"
#include "chrome/browser/magican/runtime/container_create_internal.h"
#include "chrome/browser/magican/runtime/container_env_file.h"
#include "chrome/browser/magican/runtime/container_update.h"
#include "chrome/browser/magican/runtime/container_update_internal.h"
#include "chrome/browser/magican/runtime/lifecycle_owner.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;

constexpr char kOpenAiValue[] = "sk-open-123";
constexpr char kAnthropicValue[] = "sk-ant-456";
constexpr char kImage[] = "ghcr.io/magicbeanbs100x/magician:latest";

ToolResult Exited(int code, std::string out = "", std::string err = "") {
  ToolResult result;
  result.launched = true;
  result.exit_code = code;
  result.out = std::move(out);
  result.err = std::move(err);
  return result;
}

ContainerApiKeys Keys(std::string_view toml) {
  base::expected<ContainerApiKeys, std::string> keys =
      ContainerApiKeysTestAccess::Read(toml);
  EXPECT_TRUE(keys.has_value());
  return keys.has_value() ? std::move(*keys) : ContainerApiKeys();
}

ContainerApiKeys BothKeys() {
  return Keys(std::string("[api_keys]\nopenai_api_key = \"") + kOpenAiValue +
              "\"\nanthropic_api_key = \"" + kAnthropicValue + "\"\n");
}

// Answers from a script, records each argv, and reads the env-file a `run`
// names while the run is in flight, as the real CLI would.
class ScriptedCli : public ContainerCli {
 public:
  ScriptedCli(ContainerTool tool, std::deque<ToolResult> results);
  ~ScriptedCli() override;

  ContainerTool tool() const override;
  ToolResult Run(const Args& args, base::TimeDelta timeout) override;

  const std::vector<Args>& calls() const { return calls_; }
  const std::optional<std::string>& env_file_contents() const {
    return env_file_contents_;
  }
  const std::optional<base::FilePath>& env_file() const { return env_file_; }

  // When set, each call records whether this directory held anything then.
  std::optional<base::FilePath> watched_dir;
  std::vector<bool> watched_dir_held_something;

 private:
  const ContainerTool tool_;
  std::deque<ToolResult> results_;
  std::vector<Args> calls_;
  std::optional<std::string> env_file_contents_;
  std::optional<base::FilePath> env_file_;
  std::string update_label_;
};

ScriptedCli::ScriptedCli(ContainerTool tool, std::deque<ToolResult> results)
    : tool_(tool), results_(std::move(results)) {}

ScriptedCli::~ScriptedCli() = default;

ContainerTool ScriptedCli::tool() const {
  return tool_;
}

ToolResult ScriptedCli::Run(const Args& args, base::TimeDelta timeout) {
  calls_.push_back(args);
  if (watched_dir) {
    watched_dir_held_something.push_back(!base::IsDirectoryEmpty(*watched_dir));
  }
  for (size_t i = 0; i + 1 < args.size(); ++i) {
    const std::string label_prefix = base::StrCat({kContainerUpdateLabel, "="});
    if (args[i] == "--label" && args[i + 1].starts_with(label_prefix)) {
      update_label_ = args[i + 1].substr(label_prefix.size());
    }
    if (args[i] == "--env-file") {
      env_file_ = base::FilePath(args[i + 1]);
      std::string contents;
      if (base::ReadFileToString(*env_file_, &contents)) {
        env_file_contents_ = std::move(contents);
      }
    }
  }
  if (results_.empty()) {
    ADD_FAILURE() << "unexpected container CLI call";
    return {};
  }
  ToolResult next = std::move(results_.front());
  results_.pop_front();
  base::ReplaceSubstringsAfterOffset(&next.out, 0, "$UPDATE_LABEL",
                                     update_label_);
  return next;
}

class FakeCreateHost : public ContainerCreateHost {
 public:
  FakeCreateHost();
  ~FakeCreateHost() override;

  base::FilePath ContainerProgram() override { return program; }
  base::expected<void, std::string> SeedRuntimeRoot(
      const base::FilePath& data_dir) override {
    seeded.push_back(data_dir);
    return base::ok();
  }
  base::expected<std::vector<std::string>, std::string> PrepareKeyring(
      ContainerTool tool,
      const ContainerCreateConfig& config) override {
    ++keyring_calls;
    return keyring;
  }
  void RemoveStaleEnvFiles() override {
    ++stale_sweeps;
    RemoveStaleContainerEnvFiles(OpenRunDir().get(), run_dir.GetPath());
  }
  base::expected<std::unique_ptr<ContainerEnvFile>, std::string> WriteEnvFile(
      std::string_view contents) override {
    ++env_file_writes;
    if (fail_env_file_write) {
      return base::unexpected(std::string("env-file write failed"));
    }
    return ContainerEnvFile::Create(OpenRunDir(), run_dir.GetPath(), contents);
  }
  ToolResult RunAdminScript(const std::string& script) override {
    admin_scripts.push_back(script);
    return admin_result;
  }
  void Pause(base::TimeDelta delay) override { pauses.push_back(delay); }

  base::ScopedFD OpenRunDir() const {
    return base::ScopedFD(
        HANDLE_EINTR(open(run_dir.GetPath().value().c_str(),
                          O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
  }

  base::ScopedTempDir run_dir;
  base::FilePath program;
  base::expected<std::vector<std::string>, std::string> keyring;
  ToolResult admin_result;
  std::vector<base::FilePath> seeded;
  int keyring_calls = 0;
  int stale_sweeps = 0;
  int env_file_writes = 0;
  bool fail_env_file_write = false;
  std::vector<std::string> admin_scripts;
  std::vector<base::TimeDelta> pauses;
};

FakeCreateHost::FakeCreateHost()
    : program("/opt/homebrew/bin/docker"),
      keyring(
          Args{"-v", "/d:/data", "-e", "MAGICIAN_KEYRING_STATE_DIR=/keyring"}),
      admin_result(Exited(0)) {
  CHECK(run_dir.CreateUniqueTempDir());
}

FakeCreateHost::~FakeCreateHost() = default;

ContainerCreateConfig DefaultCreate() {
  return ContainerCreateConfigFor(RuntimeConfig(), base::FilePath("/d"));
}

// No argv the CLI ever saw holds a key value, whole or in part of an arg.
void ExpectNoValueOnArgv(const ScriptedCli& cli) {
  for (const Args& call : cli.calls()) {
    for (const std::string& arg : call) {
      EXPECT_EQ(arg.find(kOpenAiValue), std::string::npos) << arg;
      EXPECT_EQ(arg.find(kAnthropicValue), std::string::npos) << arg;
    }
  }
}

// C1, 2 Dec 16:40: both ports on loopback by default; a LAN publish is
// only what an explicit opt-in would ask for.
TEST(MagicanContainerCreate, BothPortsArePublishedOnLoopback) {
  const std::array<ContainerPublish, 2> publishes =
      ContainerPublishes(3002, 13003, /*expose_lan=*/false);
  EXPECT_EQ(PublishSpec(publishes[0]), "127.0.0.1:3002:3002");
  EXPECT_EQ(PublishSpec(publishes[1]), "127.0.0.1:13003:3003");
  EXPECT_EQ(PublishSpec({.host_port = 3002,
                         .container_port = 3002,
                         .address = PublishAddress::kAllInterfaces}),
            "3002:3002");
  EXPECT_EQ(CpuLimitText(2.0), "2");
  EXPECT_EQ(CpuLimitText(1.5), "1.5");
}

TEST(MagicanContainerCreate, DockerArgvIsTaurisWithTheKeysInAFile) {
  const Args args =
      ContainerRunArgs(ContainerTool::kDocker, DefaultCreate(),
                       {"-v", "/d:/data"}, base::FilePath("/run/x/env"));
  EXPECT_EQ(
      args,
      (Args{"run",        "-d",
            "--name",     "magician",
            "--restart",  "unless-stopped",
            "-v",         "/d:/data",
            "-p",         "127.0.0.1:3002:3002",
            "-p",         "127.0.0.1:3003:3003",
            "--cpus",     "2",
            "--memory",   "4g",
            "-e",         "MAGICIAN_ROOT_DIR=/data",
            "-e",         "MAGICIAN_HOST_GATEWAY_URL=http://127.0.0.1:3017",
            "-e",         "MAGICIAN_CONTAINER_HOST=host.docker.internal",
            "-e",         "MAGICUTOR_TRUST_GATEWAY=1",
            "--env-file", "/run/x/env",
            kImage}));
}

TEST(MagicanContainerCreate, AppleArgvHasNoRestartPolicyAndItsOwnHost) {
  RuntimeConfig config;
  config.container_name = "box";
  config.container_image = "img:2";
  config.magician_port = 4002;
  config.magicutor_port = 4003;
  config.cpu_cores = 1.5;
  config.memory_gb = 8;
  config.host_gateway_enabled = false;
  const Args args =
      ContainerRunArgs(ContainerTool::kAppleContainer,
                       ContainerCreateConfigFor(config, base::FilePath("/d")),
                       {}, base::FilePath());
  EXPECT_EQ(args,
            (Args{"run", "-d", "--name", "box", "-p", "127.0.0.1:4002:3002",
                  "-p", "127.0.0.1:4003:3003", "--cpus", "1.5", "--memory",
                  "8g", "-e", "MAGICIAN_ROOT_DIR=/data", "-e",
                  "MAGICIAN_CONTAINER_HOST=host.container.internal", "-e",
                  "MAGICUTOR_TRUST_GATEWAY=1", "img:2"}));
}

// P4-setup-split: the LAN opt-in publishes Magician's port on every
// interface and keeps Magicutor's on loopback; the default stays loopback.
TEST(MagicanContainerCreate, ExposeLanPublishesOnlyMagicianOnEveryInterface) {
  EXPECT_FALSE(DefaultCreate().expose_lan);
  RuntimeConfig config;
  config.expose_lan = true;
  const ContainerCreateConfig create =
      ContainerCreateConfigFor(config, base::FilePath("/d"));
  EXPECT_TRUE(create.expose_lan);
  const Args args = ContainerRunArgs(ContainerTool::kDocker, create, {},
                                     base::FilePath("/run/x/env"));
  const auto publish = std::ranges::find(args, "-p");
  ASSERT_NE(publish, args.end());
  ASSERT_LT(std::distance(args.begin(), publish) + 3,
            static_cast<std::ptrdiff_t>(args.size()));
  EXPECT_EQ(*(publish + 1), "3002:3002");
  EXPECT_EQ(*(publish + 2), "-p");
  EXPECT_EQ(*(publish + 3), "127.0.0.1:3003:3003");
  EXPECT_EQ(std::ranges::count(args, "-p"), 2);
}

TEST(MagicanContainerCreate, KeysGoOnlyInTheEnvFileWhichIsGoneAfterRun) {
  FakeCreateHost host;
  ScriptedCli cli(ContainerTool::kDocker, {Exited(0)});
  const ContainerApiKeys keys = BothKeys();
  EXPECT_TRUE(CreateContainer(cli, host, DefaultCreate(), keys).has_value());

  ASSERT_EQ(cli.calls().size(), 1u);
  ASSERT_TRUE(cli.env_file().has_value());
  EXPECT_EQ(cli.calls()[0],
            ContainerRunArgs(ContainerTool::kDocker, DefaultCreate(),
                             *host.keyring, *cli.env_file()));
  // The CLI read the keys from the file...
  EXPECT_EQ(cli.env_file_contents(),
            std::string("OPENAI_API_KEY=") + kOpenAiValue +
                "\nANTHROPIC_API_KEY=" + kAnthropicValue + "\n");
  // ...never from argv, and the file and its directory are gone.
  ExpectNoValueOnArgv(cli);
  EXPECT_FALSE(base::PathExists(*cli.env_file()));
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
  EXPECT_EQ(host.seeded, (std::vector<base::FilePath>{base::FilePath("/d")}));
}

// The parts of a key a CLI might print: whole, cut off, wrapped or quoted.
std::string KeyBearingOutput() {
  return std::string("docker: invalid env file line OPENAI_API_KEY=") +
         kOpenAiValue + " and " + kAnthropicValue + "\nsk-open-1\n'sk-a'\n" +
         "ANTHROPIC_API_KEY=sk-\nant-456\n";
}

// X1 r2 I1: the reply is a fixed text, so no part of a key in the child's
// output can reach it, redactable or not.
TEST(MagicanContainerCreate, AFailedRunRemovesTheFileAndReportsAFixedText) {
  FakeCreateHost host;
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(125, KeyBearingOutput(), KeyBearingOutput())});
  const ContainerApiKeys keys = BothKeys();
  const ContainerResult result =
      CreateContainer(cli, host, DefaultCreate(), keys);
  EXPECT_EQ(result, base::unexpected(
                        std::string("Container create failed (exit 125)")));
  ExpectNoValueOnArgv(cli);
  ASSERT_TRUE(cli.env_file().has_value());
  EXPECT_FALSE(base::PathExists(*cli.env_file()));
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

TEST(MagicanContainerCreate, ATimedOutRunRemovesTheFile) {
  FakeCreateHost host;
  ToolResult hung = Exited(-1);
  hung.timed_out = true;
  ScriptedCli cli(ContainerTool::kDocker, {hung});
  const ContainerResult result =
      CreateContainer(cli, host, DefaultCreate(), BothKeys());
  EXPECT_EQ(result, base::unexpected(std::string(
                        "Container create failed: timed out after 1800 "
                        "seconds")));
  ASSERT_TRUE(cli.env_file().has_value());
  EXPECT_FALSE(base::PathExists(*cli.env_file()));
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

TEST(MagicanContainerCreate, NoKeysMeansNoEnvFile) {
  FakeCreateHost host;
  ScriptedCli cli(ContainerTool::kDocker, {Exited(0)});
  EXPECT_TRUE(CreateContainer(cli, host, DefaultCreate(), ContainerApiKeys())
                  .has_value());
  EXPECT_EQ(host.env_file_writes, 0);
  ASSERT_EQ(cli.calls().size(), 1u);
  EXPECT_FALSE(cli.env_file().has_value());
  EXPECT_EQ(cli.calls()[0],
            ContainerRunArgs(ContainerTool::kDocker, DefaultCreate(),
                             *host.keyring, base::FilePath()));
}

// Self r1 I1: a create without keys still removes what a browser that died
// during an earlier create left.
TEST(MagicanContainerCreate, ACreateWithoutKeysRemovesALeftoverEnvFile) {
  FakeCreateHost host;
  const base::FilePath leftover = host.run_dir.GetPath().Append(
      std::string(kContainerEnvDirPrefix) + "dead");
  ASSERT_TRUE(base::CreateDirectory(leftover));
  ASSERT_TRUE(base::WriteFile(leftover.Append(kContainerEnvFileName),
                              "OPENAI_API_KEY=sk-left-behind\n"));
  ScriptedCli cli(ContainerTool::kDocker, {Exited(0)});
  EXPECT_TRUE(CreateContainer(cli, host, DefaultCreate(), ContainerApiKeys())
                  .has_value());
  EXPECT_EQ(host.stale_sweeps, 1);
  EXPECT_FALSE(base::PathExists(leftover));
  EXPECT_EQ(host.env_file_writes, 0);
}

TEST(MagicanContainerCreate,
     AValueAFileCannotCarryStopsBeforeAnythingIsWritten) {
  FakeCreateHost host;
  ScriptedCli cli(ContainerTool::kDocker, {});
  const ContainerResult result =
      CreateContainer(cli, host, DefaultCreate(),
                      Keys("[api_keys]\nopenai_api_key = \"sk-open\\nX=1\"\n"));
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("OPENAI_API_KEY"), std::string::npos);
  EXPECT_EQ(result.error().find("sk-open"), std::string::npos);
  EXPECT_EQ(host.env_file_writes, 0);
  EXPECT_TRUE(cli.calls().empty());
  // Self r1 I2: before the seed and the keyring too.
  EXPECT_TRUE(host.seeded.empty());
  EXPECT_EQ(host.keyring_calls, 0);
}

// Self r1 I2: on Apple Container, before the system start and the
// administrator prompt.
TEST(MagicanContainerCreate, AppleRefusesABadValueBeforeTheAdminPrompt) {
  FakeCreateHost host;
  host.program = base::FilePath("/opt/homebrew/bin/container");
  ScriptedCli cli(ContainerTool::kAppleContainer, {});
  const ContainerResult result = CreateContainer(
      cli, host, DefaultCreate(),
      Keys("[api_keys]\nanthropic_api_key = \"sk-ant\\u2028x\"\n"));
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("ANTHROPIC_API_KEY"), std::string::npos);
  EXPECT_TRUE(cli.calls().empty());
  EXPECT_TRUE(host.admin_scripts.empty());
  EXPECT_EQ(host.keyring_calls, 0);
}

TEST(MagicanContainerCreate, AKeyringFailureCreatesNothing) {
  FakeCreateHost host;
  host.keyring = base::unexpected(
      std::string("Container keyring provisioning failed: KeyError"));
  ScriptedCli cli(ContainerTool::kDocker, {});
  EXPECT_EQ(CreateContainer(cli, host, DefaultCreate(), BothKeys()),
            base::unexpected(std::string(
                "Container keyring provisioning failed: KeyError")));
  EXPECT_EQ(host.env_file_writes, 0);
  EXPECT_TRUE(cli.calls().empty());
}

TEST(MagicanContainerCreate, AppleStartsItsSystemAndChecksDnsFirst) {
  FakeCreateHost host;
  host.program = base::FilePath("/opt/homebrew/bin/container");
  ScriptedCli cli(
      ContainerTool::kAppleContainer,
      {Exited(1), Exited(0), Exited(0),
       Exited(0, "other.example\nhost.container.internal\n"), Exited(0)});
  EXPECT_TRUE(
      CreateContainer(cli, host, DefaultCreate(), BothKeys()).has_value());
  ASSERT_EQ(cli.calls().size(), 5u);
  EXPECT_EQ(cli.calls()[0], (Args{"system", "status"}));
  EXPECT_EQ(cli.calls()[1],
            (Args{"system", "start", "--enable-kernel-install"}));
  EXPECT_EQ(cli.calls()[2], (Args{"system", "status"}));
  EXPECT_EQ(cli.calls()[3], (Args{"system", "dns", "list", "--quiet"}));
  EXPECT_EQ(cli.calls()[4].front(), "run");
  EXPECT_TRUE(host.admin_scripts.empty());
  ExpectNoValueOnArgv(cli);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

TEST(MagicanContainerCreate, AppleAsksTheAdministratorForAMissingDomain) {
  FakeCreateHost host;
  host.program = base::FilePath("/opt/homebrew/bin/container");
  ScriptedCli cli(
      ContainerTool::kAppleContainer,
      {Exited(0, "other.example\n"), Exited(0, "host.container.internal\n")});
  EXPECT_TRUE(EnsureAppleHostDns(cli, host, [](double, std::string_view) {
              }).has_value());
  EXPECT_EQ(host.admin_scripts,
            (std::vector<std::string>{AdminShellScript(
                "/opt/homebrew/bin/container system dns create "
                "host.container.internal --localhost 203.0.113.113",
                kAppleDnsDescription)}));
}

TEST(MagicanContainerCreate, AppleDnsRefusalsAreTaurisTexts) {
  FakeCreateHost host;
  host.program = base::FilePath("/opt/homebrew/bin/container");
  host.admin_result = Exited(1, "", "execution error: User canceled. (-128)");
  ScriptedCli cancelled(ContainerTool::kAppleContainer, {Exited(0, "")});
  EXPECT_EQ(
      EnsureAppleHostDns(cancelled, host, [](double, std::string_view) {}),
      base::unexpected(std::string(
          "Cancelled by user. You can configure Apple Container access "
          "to Magican host services manually.")));

  host.admin_result = Exited(0);
  ScriptedCli forgot(ContainerTool::kAppleContainer,
                     {Exited(0, ""), Exited(0, "")});
  EXPECT_EQ(EnsureAppleHostDns(forgot, host, [](double, std::string_view) {}),
            base::unexpected(
                std::string("Apple Container did not retain the required "
                            "`host.container.internal` localhost domain")));
}

TEST(MagicanContainerCreate, AnOddProgramPathNeverReachesTheAdminShell) {
  FakeCreateHost host;
  host.program = base::FilePath("/tmp/x; rm -rf ~/container");
  ScriptedCli cli(ContainerTool::kAppleContainer, {Exited(0, "")});
  EXPECT_FALSE(EnsureAppleHostDns(cli, host, [](double, std::string_view) {
               }).has_value());
  EXPECT_TRUE(host.admin_scripts.empty());
}

TEST(MagicanContainerCreate, AdminScriptEscapesQuotesAndBackslashes) {
  EXPECT_EQ(AdminShellScript("a \"b\" \\c", "x\"y"),
            "do shell script \"a \\\"b\\\" \\\\c\" with administrator "
            "privileges with prompt \"Magican needs to x\\\"y\"");
  EXPECT_TRUE(DnsDomainListContains(" host.container.internal \n",
                                    kAppleContainerHost));
  EXPECT_FALSE(DnsDomainListContains("host.container.internal.evil\n",
                                     kAppleContainerHost));
}

class RecordingPorts : public PortOps {
 public:
  explicit RecordingPorts(PortConflicts conflicts);
  ~RecordingPorts() override;

  PortConflicts Check(base::span<const ContainerPublish> publishes) override {
    ++checks;
    return conflicts_;
  }
  std::vector<uint16_t> Free(
      base::span<const PortConflict> conflicts) override {
    for (const PortConflict& conflict : conflicts) {
      freed.push_back(conflict.port);
    }
    return {};
  }
  // The in-process probe: `unknown` when set, else the first conflict's
  // port held, which Check reports.
  std::optional<BlockedPort> FirstNotFree(
      base::span<const ContainerPublish> publishes) override {
    ++probes;
    if (unknown) {
      return BlockedPort{.port = *unknown, .probe = PortProbe::kUnknown};
    }
    if (conflicts_.empty()) {
      return std::nullopt;
    }
    return BlockedPort{.port = conflicts_.front().port,
                       .probe = PortProbe::kHeld};
  }
  std::optional<uint16_t> FirstUnknown(
      base::span<const ContainerPublish> publishes) override {
    ++unknown_probes;
    return unknown_at_once;
  }
  // No other socket holds 127.0.0.1 exactly.
  PortProbe ProbeLoopback(uint16_t port) override {
    loopback_probed.push_back(port);
    return PortProbe::kFree;
  }

  // A port no probe can check (C1, 3 Dec 00:05): `unknown_at_once` is what
  // the check before a stop or rm (FirstUnknown) answers, and `unknown`
  // what the pre-flight (FirstNotFree) answers, so a port can fail between
  // the two.
  std::optional<uint16_t> unknown_at_once;
  std::optional<uint16_t> unknown;
  int checks = 0;
  int probes = 0;
  int unknown_probes = 0;
  std::vector<uint16_t> freed;
  std::vector<uint16_t> loopback_probed;

 private:
  const PortConflicts conflicts_;
};

RecordingPorts::RecordingPorts(PortConflicts conflicts)
    : conflicts_(std::move(conflicts)) {}

RecordingPorts::~RecordingPorts() = default;

TEST(MagicanContainerCreate, RecreateStopsRemovesWaitsAndCreates) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker, {Exited(0, "running|img|x"),
                                           Exited(0), Exited(0), Exited(0)});
  cli.watched_dir = host.run_dir.GetPath();
  const ContainerStartResult recreate = RecreateContainer(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), BothKeys());
  EXPECT_TRUE(recreate.result.has_value());
  EXPECT_FALSE(recreate.port_conflict.has_value());
  ASSERT_EQ(cli.calls().size(), 4u);
  EXPECT_EQ(cli.calls()[0].front(), "inspect");
  EXPECT_EQ(cli.calls()[1], (Args{"stop", "magician"}));
  EXPECT_EQ(cli.calls()[2], (Args{"rm", "magician"}));
  EXPECT_EQ(cli.calls()[3].front(), "run");
  // X1 r2 I2: the env-file was there before the old container was touched.
  EXPECT_EQ(cli.watched_dir_held_something,
            (std::vector<bool>{true, true, true, true}));
  EXPECT_EQ(host.env_file_writes, 1);
  // Checked once, before the stop (commands.rs:1881); `run` uses that
  // run's launch args instead of running the provisioner again
  // (docker.rs:212).
  EXPECT_EQ(host.keyring_calls, 1);
  EXPECT_EQ(host.pauses,
            (std::vector<base::TimeDelta>{base::Milliseconds(500)}));
  // C1 12:25: the in-process probe after the removal; free ports spawn no
  // lsof check.
  EXPECT_EQ(ports.probes, 1);
  EXPECT_EQ(ports.checks, 0);
  ExpectNoValueOnArgv(cli);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// C1, 2 Dec 20:50: recreate_loopback is this recreate with magician.toml as
// it is. A container Tauri published on every interface comes back with
// both ports on 127.0.0.1 only, staged before the old one is touched.
TEST(MagicanContainerCreate, RecreateLoopbackRepublishesBothPortsOnLoopback) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker, {Exited(0, "running|img|x"),
                                           Exited(0), Exited(0), Exited(0)});
  cli.watched_dir = host.run_dir.GetPath();
  const ContainerStartResult recreate = RecreateContainer(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), BothKeys());
  EXPECT_TRUE(recreate.result.has_value());
  ASSERT_EQ(cli.calls().size(), 4u);
  EXPECT_EQ(cli.calls()[1], (Args{"stop", "magician"}));
  EXPECT_EQ(cli.calls()[2], (Args{"rm", "magician"}));
  const Args& run = cli.calls()[3];
  ASSERT_EQ(run.front(), "run");
  std::vector<std::string> published;
  for (size_t i = 0; i + 1 < run.size(); ++i) {
    if (run[i] == "-p") {
      published.push_back(run[i + 1]);
    }
  }
  EXPECT_EQ(published, (std::vector<std::string>{"127.0.0.1:3002:3002",
                                                 "127.0.0.1:3003:3003"}));
  EXPECT_EQ(cli.watched_dir_held_something,
            (std::vector<bool>{true, true, true, true}));
  EXPECT_TRUE(ports.loopback_probed.empty());
  EXPECT_TRUE(ports.freed.empty());
}

TEST(MagicanContainerCreate, RecreateTouchesNothingWhenTheKeyringFails) {
  FakeCreateHost host;
  host.keyring = base::unexpected(std::string("custody refused"));
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker, {});
  const ContainerStartResult recreate = RecreateContainer(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), BothKeys());
  EXPECT_EQ(recreate.result, base::unexpected(std::string("custody refused")));
  EXPECT_TRUE(cli.calls().empty());
  EXPECT_EQ(ports.checks, 0);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_EQ(host.env_file_writes, 0);
}

// X1 r2 I2: an env-file that cannot be made costs nothing: no inspect, stop
// or rm, no pause and no port step.
TEST(MagicanContainerCreate, RecreateTouchesNothingWhenTheEnvFileFails) {
  FakeCreateHost host;
  host.fail_env_file_write = true;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker, {});
  const ContainerStartResult recreate = RecreateContainer(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), BothKeys());
  EXPECT_EQ(recreate.result,
            base::unexpected(std::string("env-file write failed")));
  EXPECT_TRUE(cli.calls().empty());
  EXPECT_TRUE(host.pauses.empty());
  EXPECT_EQ(ports.checks, 0);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// The same on Apple Container, whose system and DNS steps are staged too.
TEST(MagicanContainerCreate, AppleRecreateTouchesNothingWhenTheEnvFileFails) {
  FakeCreateHost host;
  host.program = base::FilePath("/opt/homebrew/bin/container");
  host.fail_env_file_write = true;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kAppleContainer,
                  {Exited(0), Exited(0, "host.container.internal\n")});
  EXPECT_EQ(RecreateContainer(cli, host, ports, RuntimeConfig(),
                              DefaultCreate(), BothKeys())
                .result,
            base::unexpected(std::string("env-file write failed")));
  ASSERT_EQ(cli.calls().size(), 2u);
  EXPECT_EQ(cli.calls()[0], (Args{"system", "status"}));
  EXPECT_EQ(cli.calls()[1], (Args{"system", "dns", "list", "--quiet"}));
  EXPECT_EQ(ports.checks, 0);
  EXPECT_EQ(ports.probes, 0);
}

// A stage dropped before `run` (a refused port, a failed stop) removes its
// env-file.
TEST(MagicanContainerCreate, AStageThatNeverRunsLeavesNoEnvFile) {
  FakeCreateHost host;
  ScriptedCli cli(ContainerTool::kDocker, {});
  base::expected<std::unique_ptr<ContainerCreateStage>, std::string> stage =
      StageContainerCreate(cli, host, DefaultCreate(), BothKeys());
  ASSERT_TRUE(stage.has_value());
  EXPECT_TRUE((*stage)->has_env_file());
  EXPECT_FALSE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
  stage->reset();
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
  EXPECT_TRUE(cli.calls().empty());
}

// Self r1 I2: a value the env-file cannot carry is refused while the old
// container is intact: no inspect, stop or rm, and no keyring run.
TEST(MagicanContainerCreate, RecreateTouchesNothingWhenAKeyCannotBePassed) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker, {});
  const ContainerStartResult recreate =
      RecreateContainer(cli, host, ports, RuntimeConfig(), DefaultCreate(),
                        Keys("[api_keys]\nopenai_api_key = \"sk-open\\rX\"\n"));
  ASSERT_FALSE(recreate.result.has_value());
  EXPECT_NE(recreate.result.error().find("OPENAI_API_KEY"), std::string::npos);
  EXPECT_EQ(recreate.result.error().find("sk-open"), std::string::npos);
  EXPECT_FALSE(recreate.port_conflict.has_value());
  EXPECT_TRUE(cli.calls().empty());
  EXPECT_EQ(host.keyring_calls, 0);
  EXPECT_TRUE(host.pauses.empty());
  EXPECT_EQ(ports.checks, 0);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_EQ(host.env_file_writes, 0);
}

// Tauri frees every holder here; the browser never signals a foreign one
// without the page's click (D6).
TEST(MagicanContainerCreate, RecreateReportsAForeignPortHolder) {
  FakeCreateHost host;
  const PortConflicts foreign = {PortConflict(3003, {PortHolder(11)})};
  RecordingPorts ports(foreign);
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0, "exited|img|x"), Exited(0), Exited(1)});
  const ContainerStartResult recreate = RecreateContainer(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), BothKeys());
  // C1 12:25: the fixed text, and no `run`.
  EXPECT_EQ(recreate.result,
            base::unexpected(
                std::string("Port 3003 is already in use by another app")));
  ASSERT_TRUE(recreate.port_conflict.has_value());
  EXPECT_TRUE(ports.freed.empty());
  // The held port asks the managed container first (missing), then lsof.
  ASSERT_EQ(cli.calls().size(), 3u);
  EXPECT_EQ(cli.calls()[1], (Args{"rm", "magician"}));
  EXPECT_EQ(cli.calls()[2].front(), "inspect");
  // Staged before the removal (X1 r2 I2), and gone with the refusal.
  EXPECT_EQ(host.env_file_writes, 1);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// C1 15:30, X3 r3 I6: after the removal a runtime forwarder on the port is
// another container's (the managed one is gone), so the create is refused
// and nothing is freed. A port only a forwarder holds is never offered for
// freeing either (self c1-1530 r1 I1).
TEST(MagicanContainerCreate, RecreateNeverTakesAForwarderForItsOwn) {
  FakeCreateHost host;
  PortHolder forwarder(10);
  forwarder.executable = base::FilePath(
      "/Applications/Docker.app/Contents/MacOS/com.docker.backend");
  forwarder.app_name = "Docker";
  RecordingPorts ports({PortConflict(3002, {forwarder})});
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0, "exited|img|x"), Exited(0), Exited(1)});
  const ContainerStartResult recreate = RecreateContainer(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), BothKeys());
  EXPECT_EQ(recreate.result,
            base::unexpected(std::string("Port 3002 is in use by Docker")));
  EXPECT_FALSE(recreate.already_running);
  EXPECT_FALSE(recreate.port_conflict.has_value());
  EXPECT_TRUE(ports.freed.empty());
  ASSERT_EQ(cli.calls().size(), 3u);
  EXPECT_EQ(cli.calls()[1], (Args{"rm", "magician"}));
  EXPECT_EQ(cli.calls()[2].front(), "inspect");
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// C1, 3 Dec 00:05: a port the probe cannot check (EACCES below 1024, say)
// would fail the pre-flight after the rm. The recreate is refused before
// anything is staged, stopped or removed: the old container stays, and
// nothing is offered for freeing.
TEST(MagicanContainerCreate, RecreateKeepsTheContainerForAPortItCannotCheck) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ports.unknown_at_once = 3002;
  ports.unknown = 3002;
  ScriptedCli cli(ContainerTool::kDocker, {});
  const ContainerStartResult recreate = RecreateContainer(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), BothKeys());
  EXPECT_EQ(recreate.result,
            base::unexpected(std::string("Can't check port 3002")));
  EXPECT_FALSE(recreate.already_running);
  EXPECT_FALSE(recreate.port_conflict.has_value());
  EXPECT_TRUE(cli.calls().empty());
  EXPECT_EQ(ports.unknown_probes, 1);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_EQ(ports.checks, 0);
  EXPECT_TRUE(ports.freed.empty());
  EXPECT_EQ(host.env_file_writes, 0);
  EXPECT_EQ(host.keyring_calls, 0);
  EXPECT_TRUE(host.pauses.empty());
}

// X3 x3fix-eacces r1 m1: the managed recreate (restart_with_new_config,
// recreate_loopback) refuses a port it cannot check before the keys are
// read: no read, no keyring, no env-file, no CLI.
TEST(MagicanContainerCreate, RecreateReadsNoKeysForAPortItCannotCheck) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ports.unknown_at_once = 3003;
  ScriptedCli cli(ContainerTool::kDocker, {});
  int reads = 0;
  const ContainerStartResult recreate = RecreateContainerReadingKeys(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), [&reads] {
        ++reads;
        return base::expected<ContainerApiKeys, std::string>(BothKeys());
      });
  EXPECT_EQ(recreate.result,
            base::unexpected(std::string("Can't check port 3003")));
  EXPECT_FALSE(recreate.port_conflict.has_value());
  EXPECT_EQ(reads, 0);
  EXPECT_TRUE(cli.calls().empty());
  EXPECT_EQ(ports.unknown_probes, 1);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_EQ(host.env_file_writes, 0);
  EXPECT_EQ(host.keyring_calls, 0);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// With every port checkable, the keys are read once, after the check, and
// then RecreateContainer runs, its own check again first; a failed read is
// refused with its text and touches nothing.
TEST(MagicanContainerCreate, RecreateReadsTheKeysAfterThePortCheck) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker, {Exited(0, "running|img|x"),
                                           Exited(0), Exited(0), Exited(0)});
  cli.watched_dir = host.run_dir.GetPath();
  int reads = 0;
  int probes_at_read = -1;
  ContainerStartResult recreate = RecreateContainerReadingKeys(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), [&] {
        ++reads;
        probes_at_read = ports.unknown_probes;
        return base::expected<ContainerApiKeys, std::string>(BothKeys());
      });
  EXPECT_TRUE(recreate.result.has_value());
  EXPECT_EQ(reads, 1);
  EXPECT_EQ(probes_at_read, 1);
  EXPECT_EQ(ports.unknown_probes, 2);
  ASSERT_EQ(cli.calls().size(), 4u);
  EXPECT_EQ(cli.calls()[3].front(), "run");
  ExpectNoValueOnArgv(cli);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));

  FakeCreateHost unread_host;
  RecordingPorts unread_ports({});
  ScriptedCli unread_cli(ContainerTool::kDocker, {});
  recreate = RecreateContainerReadingKeys(
      unread_cli, unread_host, unread_ports, RuntimeConfig(), DefaultCreate(),
      [] {
        return base::expected<ContainerApiKeys, std::string>(
            base::unexpected(std::string("Could not locate magician.toml")));
      });
  EXPECT_EQ(recreate.result,
            base::unexpected(std::string("Could not locate magician.toml")));
  EXPECT_TRUE(unread_cli.calls().empty());
  EXPECT_EQ(unread_ports.probes, 0);
  EXPECT_EQ(unread_host.env_file_writes, 0);
  EXPECT_EQ(unread_host.keyring_calls, 0);

  // A port that cannot be checked by the time the keys are read is still
  // refused before the stage.
  FakeCreateHost late_host;
  RecordingPorts late_ports({});
  ScriptedCli late_cli(ContainerTool::kDocker, {});
  recreate = RecreateContainerReadingKeys(
      late_cli, late_host, late_ports, RuntimeConfig(), DefaultCreate(),
      [&late_ports] {
        late_ports.unknown_at_once = 3002;
        return base::expected<ContainerApiKeys, std::string>(BothKeys());
      });
  EXPECT_EQ(recreate.result,
            base::unexpected(std::string("Can't check port 3002")));
  EXPECT_EQ(late_ports.unknown_probes, 2);
  EXPECT_TRUE(late_cli.calls().empty());
  EXPECT_EQ(late_host.env_file_writes, 0);
  EXPECT_EQ(late_host.keyring_calls, 0);
}

// The check before the rm finds nothing it cannot check, but the
// pre-flight after it does (a port that failed between the two): refused
// with the same text, no `run`, nothing offered.
TEST(MagicanContainerCreate, RecreateRefusesAPortThePreflightCannotCheck) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ports.unknown = 3003;
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0, "exited|img|x"), Exited(0)});
  const ContainerStartResult recreate = RecreateContainer(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), BothKeys());
  EXPECT_EQ(recreate.result,
            base::unexpected(std::string("Can't check port 3003")));
  EXPECT_FALSE(recreate.port_conflict.has_value());
  ASSERT_EQ(cli.calls().size(), 2u);
  EXPECT_EQ(cli.calls()[1], (Args{"rm", "magician"}));
  EXPECT_EQ(ports.unknown_probes, 1);
  EXPECT_EQ(ports.probes, 1);
  EXPECT_EQ(ports.checks, 0);
  EXPECT_TRUE(ports.freed.empty());
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

TEST(MagicanContainerCreate, RecreateOfAMissingContainerOnlyCreates) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker, {Exited(1), Exited(0)});
  EXPECT_TRUE(RecreateContainer(cli, host, ports, RuntimeConfig(),
                                DefaultCreate(), ContainerApiKeys())
                  .result.has_value());
  ASSERT_EQ(cli.calls().size(), 2u);
  EXPECT_EQ(cli.calls()[1].front(), "run");
}

// X1 r2 I1: the old container's environment holds the keys, so what its
// stop or removal prints is never passed on either.
TEST(MagicanContainerCreate, RecreateReportsAFixedTextForTheOldContainer) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli stop_fails(ContainerTool::kDocker,
                         {Exited(0, "running|img|x"),
                          Exited(1, KeyBearingOutput(), KeyBearingOutput())});
  EXPECT_EQ(RecreateContainer(stop_fails, host, ports, RuntimeConfig(),
                              DefaultCreate(), BothKeys())
                .result,
            base::unexpected(
                std::string("Stopping the old container failed (exit 1)")));

  ScriptedCli rm_fails(ContainerTool::kDocker,
                       {Exited(0, "exited|img|x"),
                        Exited(2, KeyBearingOutput(), KeyBearingOutput())});
  EXPECT_EQ(RecreateContainer(rm_fails, host, ports, RuntimeConfig(),
                              DefaultCreate(), BothKeys())
                .result,
            base::unexpected(
                std::string("Removing the old container failed (exit 2)")));
  EXPECT_EQ(ports.checks, 0);
  EXPECT_EQ(ports.probes, 0);
}

TEST(MagicanContainerCreate, KeyedFailuresSayHowTheStepEnded) {
  EXPECT_EQ(
      KeyedContainerFailure("Container create", ToolResult(), base::Seconds(5)),
      "Container create failed: the container CLI could not be started");
  ToolResult hung = Exited(-1, KeyBearingOutput(), KeyBearingOutput());
  hung.timed_out = true;
  EXPECT_EQ(KeyedContainerFailure("Container create", hung, base::Seconds(5)),
            "Container create failed: timed out after 5 seconds");
  EXPECT_EQ(KeyedContainerFailure("Container create",
                                  Exited(125, "", KeyBearingOutput()),
                                  base::Seconds(5)),
            "Container create failed (exit 125)");
}

// Setup's replace rule, which the recreate now shares: a restarting
// container is stopped before its removal, and a missing one is left.
TEST(MagicanContainerCreate, ReplaceStopsARestartingContainerFirst) {
  ScriptedCli restarting(ContainerTool::kDocker, {Exited(0), Exited(0)});
  EXPECT_TRUE(RemoveContainerForReplace(restarting, "magician",
                                        ContainerStatus::kRestarting)
                  .has_value());
  EXPECT_EQ(restarting.calls(),
            (std::vector<Args>{{"stop", "magician"}, {"rm", "magician"}}));

  ScriptedCli missing(ContainerTool::kDocker, {});
  EXPECT_TRUE(
      RemoveContainerForReplace(missing, "magician", ContainerStatus::kNotFound)
          .has_value());
  EXPECT_TRUE(missing.calls().empty());
}

// The production sweeps (self r1 I1) on <temp>/run, private as the owner
// marker's checks want it.
class MagicanContainerEnvSweepTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(support_.CreateUniqueTempDir());
    run_ = support_.GetPath().Append("run");
    ASSERT_TRUE(base::CreateDirectory(run_));
    ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0700));
  }

  // A container-env.<name>/env a browser left behind.
  base::FilePath Leftover(const base::FilePath& run, const std::string& name) {
    const base::FilePath dir = run.Append(kContainerEnvDirPrefix + name);
    EXPECT_TRUE(base::CreateDirectory(dir));
    EXPECT_TRUE(base::WriteFile(dir.Append(kContainerEnvFileName),
                                "OPENAI_API_KEY=sk-left-behind\n"));
    return dir;
  }

  base::ScopedTempDir support_;
  base::FilePath run_;
};

// The tests call SweepContainerEnvFilesIfLeaseFree, the startup sweep's
// decision, rather than SweepStaleContainerEnvFilesAtStartup, whose retry
// needs the thread pool; RetryRequestsShareOneChain gives the retry one.

TEST_F(MagicanContainerEnvSweepTest, SweepRemovesLeftoversAndNothingElse) {
  const base::FilePath first = Leftover(run_, "dead");
  const base::FilePath second = Leftover(run_, "killed");
  const base::FilePath relay_lock = run_.Append(kHostRelayLock);
  ASSERT_TRUE(base::WriteFile(relay_lock, ""));
  const base::FilePath other = run_.Append("keep");
  ASSERT_TRUE(base::CreateDirectory(other));
  EXPECT_TRUE(SweepStaleContainerEnvFiles(support_.GetPath()));
  EXPECT_FALSE(base::PathExists(first));
  EXPECT_FALSE(base::PathExists(second));
  EXPECT_TRUE(base::PathExists(relay_lock));
  EXPECT_TRUE(base::PathExists(other));
}

TEST_F(MagicanContainerEnvSweepTest, SweepRefusesASharedRunDirectory) {
  const base::FilePath leftover = Leftover(run_, "dead");
  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0770));
  EXPECT_TRUE(SweepStaleContainerEnvFiles(support_.GetPath()));
  EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support_.GetPath()),
            EnvSweepResult::kDone);
  EXPECT_TRUE(base::PathExists(leftover.Append(kContainerEnvFileName)));
}

TEST(MagicanContainerEnvSweep, SweepNeverFollowsASymlinkedRunDirectory) {
  base::ScopedTempDir support;
  base::ScopedTempDir elsewhere;
  ASSERT_TRUE(support.CreateUniqueTempDir());
  ASSERT_TRUE(elsewhere.CreateUniqueTempDir());
  ASSERT_TRUE(base::SetPosixFilePermissions(elsewhere.GetPath(), 0700));
  const base::FilePath target =
      elsewhere.GetPath().Append(std::string(kContainerEnvDirPrefix) + "x");
  ASSERT_TRUE(base::CreateDirectory(target));
  ASSERT_TRUE(base::WriteFile(target.Append(kContainerEnvFileName), "keep"));
  ASSERT_TRUE(base::CreateSymbolicLink(elsewhere.GetPath(),
                                       support.GetPath().Append("run")));
  EXPECT_TRUE(SweepStaleContainerEnvFiles(support.GetPath()));
  EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support.GetPath()),
            EnvSweepResult::kDone);
  EXPECT_TRUE(base::PathExists(target.Append(kContainerEnvFileName)));
}

TEST_F(MagicanContainerEnvSweepTest, StartupSweepTakesAndReleasesTheLease) {
  const base::FilePath leftover = Leftover(run_, "crashed");
  EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support_.GetPath()),
            EnvSweepResult::kDone);
  EXPECT_FALSE(base::PathExists(leftover));
  base::ScopedFD lease;
  EXPECT_EQ(TakeRuntimeLifecycleLease(support_.GetPath(), &lease),
            RunLockResult::kTaken);
}

// Another browser process's create in flight holds the lease, and the file
// may be its own, however old: nothing is touched, and the sweep asks to be
// retried under the lease (X1 r2 I3).
TEST_F(MagicanContainerEnvSweepTest, StartupSweepLeavesAHeldLeaseAlone) {
  const base::FilePath in_flight = Leftover(run_, "in-flight");
  const base::Time long_ago = base::Time::Now() - base::Hours(3);
  ASSERT_TRUE(base::TouchFile(in_flight, long_ago, long_ago));
  {
    base::ScopedFD lease;
    ASSERT_EQ(TakeRuntimeLifecycleLease(support_.GetPath(), &lease),
              RunLockResult::kTaken);
    EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support_.GetPath()),
              EnvSweepResult::kRetryLater);
    EXPECT_TRUE(base::PathExists(in_flight.Append(kContainerEnvFileName)));
  }
  // The retry, once the lease is free.
  EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support_.GetPath()),
            EnvSweepResult::kDone);
  EXPECT_FALSE(base::PathExists(in_flight));
}

// X1 r2 I3: a browser restarted right after a crash during a create holds
// the lease, so the leftover is its own and goes at once, however young.
TEST_F(MagicanContainerEnvSweepTest, StartupSweepTakesAYoungLeftover) {
  const base::FilePath young = Leftover(run_, "crashed-just-now");
  EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support_.GetPath()),
            EnvSweepResult::kDone);
  EXPECT_FALSE(base::PathExists(young));
  EXPECT_TRUE(base::PathExists(run_.Append(kRuntimeLifecycleLease)));
}

// X1 r2 I3: a leftover that cannot be unlinked asks for a retry.
TEST_F(MagicanContainerEnvSweepTest, AFailedUnlinkAsksForARetry) {
  const base::FilePath stuck =
      run_.Append(std::string(kContainerEnvDirPrefix) + "stuck");
  // unlink() refuses a directory, so an `env` that is one cannot go.
  ASSERT_TRUE(base::CreateDirectory(stuck.Append(kContainerEnvFileName)));
  EXPECT_FALSE(SweepStaleContainerEnvFiles(support_.GetPath()));
  EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support_.GetPath()),
            EnvSweepResult::kRetryLater);
  ASSERT_TRUE(base::DeleteFile(stuck.Append(kContainerEnvFileName)));
  EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support_.GetPath()),
            EnvSweepResult::kDone);
  EXPECT_FALSE(base::PathExists(stuck));
}

// Self x1r2 m3: requests while a retry is pending share its one chain,
// which a request keeps going and which stops once nothing is left.
TEST_F(MagicanContainerEnvSweepTest, RetryRequestsShareOneChain) {
  base::test::TaskEnvironment environment(
      base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  const base::FilePath support = support_.GetPath();
  const base::FilePath stuck =
      run_.Append(std::string(kContainerEnvDirPrefix) + "stuck");
  ASSERT_TRUE(base::CreateDirectory(stuck.Append(kContainerEnvFileName)));
  for (int i = 0; i < 3; ++i) {
    ScheduleContainerEnvSweep(support);
  }
  EXPECT_EQ(ContainerEnvSweepRunsForTesting(support), 0);
  environment.FastForwardBy(kEnvSweepRetryDelay);
  EXPECT_EQ(ContainerEnvSweepRunsForTesting(support), 1);

  // The leftover still cannot go; a request tops the chain up.
  ScheduleContainerEnvSweep(support);
  environment.FastForwardBy(kEnvSweepRetryDelay);
  EXPECT_EQ(ContainerEnvSweepRunsForTesting(support), 2);

  // The next run removes it, and the chain stops.
  ASSERT_TRUE(base::DeleteFile(stuck.Append(kContainerEnvFileName)));
  environment.FastForwardBy(kEnvSweepRetryDelay);
  EXPECT_EQ(ContainerEnvSweepRunsForTesting(support), 3);
  EXPECT_FALSE(base::PathExists(stuck));
  environment.FastForwardBy(kEnvSweepRetryDelay * 5);
  EXPECT_EQ(ContainerEnvSweepRunsForTesting(support), 3);

  // A later request starts a new chain.
  ScheduleContainerEnvSweep(support);
  environment.FastForwardBy(kEnvSweepRetryDelay * 5);
  EXPECT_EQ(ContainerEnvSweepRunsForTesting(support), 4);
}

// A browser that never created an env-file does not make the lease file.
TEST_F(MagicanContainerEnvSweepTest, StartupSweepWithNothingLeftDoesNothing) {
  EXPECT_EQ(SweepContainerEnvFilesIfLeaseFree(support_.GetPath()),
            EnvSweepResult::kDone);
  SweepStaleContainerEnvFilesAtStartup(support_.GetPath());
  EXPECT_TRUE(base::IsDirectoryEmpty(run_));
}

constexpr char kSystemHostContents[] = "OPENAI_API_KEY=sk-system-host\n";

int PermissionsOf(const base::FilePath& path) {
  int mode = -1;
  return base::GetPosixFilePermissions(path, &mode) ? mode : -1;
}

// Self r1 m10: the production WriteEnvFile, under the checked <support>/run.
TEST_F(MagicanContainerEnvSweepTest, SystemHostWritesAPrivateFileAndRemovesIt) {
  SystemContainerCreateHost host(base::FilePath(), base::FilePath(),
                                 support_.GetPath());
  base::expected<std::unique_ptr<ContainerEnvFile>, std::string> file =
      host.WriteEnvFile(kSystemHostContents);
  ASSERT_TRUE(file.has_value());
  const base::FilePath path = (*file)->path();
  const base::FilePath dir = path.DirName();
  EXPECT_EQ(dir.DirName(), run_);
  EXPECT_TRUE(dir.BaseName().value().starts_with(kContainerEnvDirPrefix));
  EXPECT_EQ(path.BaseName().value(), kContainerEnvFileName);
  EXPECT_EQ(PermissionsOf(dir), 0700);
  EXPECT_EQ(PermissionsOf(path), 0600);
  std::string read;
  ASSERT_TRUE(base::ReadFileToString(path, &read));
  EXPECT_EQ(read, kSystemHostContents);

  (*file)->Remove();
  EXPECT_FALSE(base::PathExists(path));
  EXPECT_FALSE(base::PathExists(dir));
  EXPECT_TRUE(base::IsDirectoryEmpty(run_));
}

TEST_F(MagicanContainerEnvSweepTest, SystemHostRefusesASharedRunDirectory) {
  ASSERT_TRUE(base::SetPosixFilePermissions(run_, 0777));
  SystemContainerCreateHost host(base::FilePath(), base::FilePath(),
                                 support_.GetPath());
  const auto file = host.WriteEnvFile(kSystemHostContents);
  ASSERT_FALSE(file.has_value());
  EXPECT_EQ(file.error().find("sk-system-host"), std::string::npos);
  EXPECT_TRUE(base::IsDirectoryEmpty(run_));
}

TEST(MagicanContainerEnvSweep, SystemHostRefusesAMissingRunDirectory) {
  base::ScopedTempDir support;
  ASSERT_TRUE(support.CreateUniqueTempDir());
  SystemContainerCreateHost host(base::FilePath(), base::FilePath(),
                                 support.GetPath());
  EXPECT_FALSE(host.WriteEnvFile(kSystemHostContents).has_value());
  EXPECT_TRUE(base::IsDirectoryEmpty(support.GetPath()));
}

TEST(MagicanContainerEnvSweep, SystemHostNeverWritesThroughASymlinkedRun) {
  base::ScopedTempDir support;
  base::ScopedTempDir elsewhere;
  ASSERT_TRUE(support.CreateUniqueTempDir());
  ASSERT_TRUE(elsewhere.CreateUniqueTempDir());
  ASSERT_TRUE(base::SetPosixFilePermissions(elsewhere.GetPath(), 0700));
  ASSERT_TRUE(base::CreateSymbolicLink(elsewhere.GetPath(),
                                       support.GetPath().Append("run")));
  SystemContainerCreateHost host(base::FilePath(), base::FilePath(),
                                 support.GetPath());
  const auto file = host.WriteEnvFile(kSystemHostContents);
  ASSERT_FALSE(file.has_value());
  EXPECT_EQ(file.error().find("sk-system-host"), std::string::npos);
  EXPECT_TRUE(base::IsDirectoryEmpty(elsewhere.GetPath()));
}

// ---- The image update (container_update.h) ----

// SHA-256 of "magician", its first twelve hex digits. Tauri hashed the name
// with BLAKE3 for the same tag (updater.rs:188-189).
constexpr char kRollbackTag[] = "magician:previous-8bc345e4ff21";
constexpr char kOldContainerId[] = "old-container-id";
constexpr char kNewContainerId[] = "new-container-id";
constexpr char kNewContainerLabel[] = "this-update";

// The managed container as the update finds it: running the configured
// image, its image id known to Docker.
ContainerRecord Running() {
  ContainerRecord record;
  record.status = ContainerStatus::kRunning;
  record.image = kImage;
  record.created_at = "2026-12-01T00:00:00Z";
  record.image_id = "sha256:old";
  record.container_id = kOldContainerId;
  return record;
}

// `docker inspect --format` printing that record.
std::string RunningOutput(std::string_view status = "running") {
  return base::StrCat({status, "|", kImage, "|2026-12-01T00:00:00Z|sha256:old|",
                       kOldContainerId, "|\n"});
}

std::string ReplacementOutput(std::string_view label = kNewContainerLabel,
                              std::string_view id = kNewContainerId) {
  return base::StrCat({"running|", kImage, "|2026-12-07T00:00:00Z|sha256:new|",
                       id, "|", label, "\n"});
}

base::expected<ContainerApiKeys, std::string> ReadBothKeys() {
  return base::expected<ContainerApiKeys, std::string>(BothKeys());
}

base::expected<ContainerApiKeys, std::string> ReadNoKeys() {
  return base::expected<ContainerApiKeys, std::string>(
      base::unexpected(std::string("The keys could not be read")));
}

// The recovery's first step, always: the configured reference gets the
// previous image back.
Args TagBack() {
  return {"tag", "sha256:old", kImage};
}

// replace_container's kAwaitingHealth step, as a first part that went whole
// ends.
ContainerUpdateProgress AwaitedHealth() {
  ContainerUpdateProgress progress;
  progress.step = ContainerUpdateStep::kAwaitingHealth;
  progress.state.rollback_tag = kRollbackTag;
  progress.state.previous = Running();
  progress.state.replacement_label = kNewContainerLabel;
  progress.state.health_target = ParseDockerRecord(ReplacementOutput());
  progress.state.was_active = true;
  progress.state.touched = true;
  progress.state.removed = true;
  return progress;
}

TEST(MagicanContainerUpdate, RollbackTagIsTwelveHexOfTheName) {
  EXPECT_EQ(ImageUpdateRollbackTag("magician"), kRollbackTag);
  EXPECT_EQ(ImageUpdateRollbackTag("box"), "magician:previous-26f8567f2569");
  // wait_for_health's limit (updater.rs:145).
  EXPECT_EQ(kImageUpdateHealthTimeout, base::Seconds(120));
}

TEST(MagicanContainerUpdate, TheFinalSentencesAreTauris) {
  ContainerUpdateState state;
  state.update_error = "Health check timed out after 120s";
  state.rollback_tag = kRollbackTag;
  const char* restored =
      "Backend update failed: Health check timed out after 120s. Restored the "
      "previous version.";
  EXPECT_EQ(RecoveredContainerUpdateText(
                state, base::expected<bool, std::string>(true)),
            restored);
  EXPECT_EQ(RecoveredContainerUpdateText(
                state, base::expected<bool, std::string>(false)),
            restored);
  EXPECT_EQ(RecoveredContainerUpdateText(
                state, base::unexpected(std::string("refused"))),
            std::string("Backend update failed: Health check timed out "
                        "after 120s. Recovery also failed: refused. Previous "
                        "image: ") +
                kRollbackTag);
}

// replace_container's first part in Tauri's order (updater.rs:179-226): the
// running image is tagged, the image pulled, the create staged, the record
// read again, and only then the old container stopped, removed and replaced.
TEST(MagicanContainerUpdate, TagsPullsReplacesAndWaitsForHealth) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(
      ContainerTool::kDocker,
      {Exited(0), Exited(0), Exited(0, RunningOutput()), Exited(0), Exited(0),
       Exited(0), Exited(0, ReplacementOutput("$UPDATE_LABEL"))});
  cli.watched_dir = host.run_dir.GetPath();
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kAwaitingHealth);
  EXPECT_EQ(progress.state.rollback_tag, kRollbackTag);
  EXPECT_TRUE(progress.state.was_active);
  EXPECT_TRUE(progress.state.touched);
  EXPECT_TRUE(progress.state.removed);
  EXPECT_TRUE(progress.state.update_error.empty());
  ASSERT_EQ(cli.calls().size(), 7u);
  // The image id the record names: the image the container runs.
  EXPECT_EQ(cli.calls()[0], (Args{"tag", "sha256:old", kRollbackTag}));
  EXPECT_EQ(cli.calls()[1], (Args{"pull", kImage}));
  EXPECT_EQ(cli.calls()[2], InspectArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(cli.calls()[3], (Args{"stop", kOldContainerId}));
  EXPECT_EQ(cli.calls()[4], (Args{"rm", kOldContainerId}));
  EXPECT_EQ(cli.calls()[5].front(), "run");
  // Staged while the old container was intact (X1 r2 I2): the env-file is
  // there before the record is read again, so before the stop. One port
  // pre-flight, after the removal.
  EXPECT_EQ(cli.watched_dir_held_something,
            (std::vector<bool>{false, false, true, true, true, true, false}));
  EXPECT_EQ(host.env_file_writes, 1);
  EXPECT_EQ(host.keyring_calls, 1);
  EXPECT_EQ(host.pauses,
            (std::vector<base::TimeDelta>{base::Milliseconds(500)}));
  EXPECT_EQ(ports.probes, 1);
  ExpectNoValueOnArgv(cli);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// As the recreate's (C1, 3 Dec 00:05): a port the probe cannot check would
// fail the pre-flight after the removal, so the update is refused before
// anything is tagged or pulled, and nothing is touched.
TEST(MagicanContainerUpdate, APortItCannotCheckRefusesBeforeTheTag) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ports.unknown_at_once = 3003;
  ScriptedCli cli(ContainerTool::kDocker, {});
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_EQ(progress.answer,
            base::unexpected(std::string("Can't check port 3003")));
  EXPECT_TRUE(cli.calls().empty());
  EXPECT_EQ(host.env_file_writes, 0);
  EXPECT_EQ(host.keyring_calls, 0);
  EXPECT_TRUE(host.pauses.empty());
  EXPECT_EQ(ports.probes, 0);
  EXPECT_EQ(ports.unknown_probes, 1);
}

TEST(MagicanContainerUpdate, AFailedTagTouchesNothing) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(1, "", "No such image\nsecond line")});
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_EQ(progress.answer,
            base::unexpected(std::string(
                "Could not save the previous backend image: `docker tag "
                "sha256:old ") + kRollbackTag +
                "` failed (exit 1): No such image"));
  EXPECT_EQ(cli.calls().size(), 1u);
  EXPECT_EQ(host.env_file_writes, 0);
  EXPECT_EQ(host.keyring_calls, 0);
  EXPECT_TRUE(host.pauses.empty());
  EXPECT_EQ(ports.probes, 0);
}

// A failure before the old container was touched: the configured reference
// gets the previous image back, first and always (the pull may have moved
// it), and nothing is started (updater.rs:231-236, 263).
TEST(MagicanContainerUpdate, AFailedPullRestoresTheReferenceAndStops) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0), Exited(1, "", "manifest unknown\nmore"),
                   Exited(0)});
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_EQ(progress.answer,
            base::unexpected(
                std::string("Backend update stopped during preparation: "
                            "`docker pull ") +
                kImage + "` failed (exit 1): manifest unknown"));
  ASSERT_EQ(cli.calls().size(), 3u);
  EXPECT_EQ(cli.calls()[2], TagBack());
  EXPECT_EQ(host.env_file_writes, 0);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_TRUE(host.pauses.empty());
}

TEST(MagicanContainerUpdate, StaleOfferStopsBeforeReadingKeysOrReplacing) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0), Exited(0), Exited(0, "[]"), Exited(0)});
  const std::string offered_digest = "sha256:" + std::string(64, 'a');
  const auto progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] {
        ADD_FAILURE() << "The image offer changed before key access";
        return ReadBothKeys();
      },
      offered_digest);
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_EQ(progress.answer,
            base::unexpected(std::string(
                "Backend update stopped during preparation: "
                "The pulled backend image does not match the offer")));
  ASSERT_EQ(cli.calls().size(), 4u);
  EXPECT_EQ(cli.calls()[2], DockerImageDigestArgs(kImage));
  EXPECT_EQ(cli.calls()[3], TagBack());
  EXPECT_EQ(host.env_file_writes, 0);
}

// prepare_keyring (updater.rs:204): keys that cannot be read stop the update
// where the pull's failure does.
TEST(MagicanContainerUpdate, UnreadableKeysStopBeforeTheOldContainer) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker, {Exited(0), Exited(0), Exited(0)});
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] { return ReadNoKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_EQ(progress.answer,
            base::unexpected(std::string(
                "Backend update stopped during preparation: The keys could "
                "not be read")));
  ASSERT_EQ(cli.calls().size(), 3u);
  EXPECT_EQ(cli.calls()[2], TagBack());
  EXPECT_EQ(host.keyring_calls, 0);
  EXPECT_EQ(host.env_file_writes, 0);
}

// The record once more, right before the old container is touched
// (updater.rs:205-212): a container that differs however it differs is not
// touched, and the reference is restored.
TEST(MagicanContainerUpdate, AChangedRecordStopsBeforeTheOldContainer) {
  const std::string answer =
      "Backend update stopped during preparation: The backend container "
      "changed during update preparation";
  struct Case {
    const char* name;
    std::string output;
  };
  const Case cases[] = {
      {"recreated since", "running|" + std::string(kImage) +
                              "|2026-12-02T00:00:00Z|sha256:old\n"},
      {"gone", ""},
      {"another image id", "running|" + std::string(kImage) +
                               "|2026-12-01T00:00:00Z|sha256:new\n"},
      {"another reference",
       "running|other:1|2026-12-01T00:00:00Z|sha256:old\n"},
  };
  for (const Case& item : cases) {
    SCOPED_TRACE(item.name);
    FakeCreateHost host;
    RecordingPorts ports({});
    const bool gone = std::string_view(item.name) == "gone";
    ScriptedCli cli(ContainerTool::kDocker,
                    {Exited(0), Exited(0),
                     gone ? Exited(1, "", "Error: No such container: magician")
                          : Exited(0, item.output),
                     Exited(0)});
    const ContainerUpdateProgress progress = StartContainerUpdate(
        cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
        [] { return ReadBothKeys(); });
    EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
    EXPECT_EQ(progress.answer, base::unexpected(std::string(answer)));
    ASSERT_EQ(cli.calls().size(), 4u);
    EXPECT_EQ(cli.calls()[2], InspectArgs(ContainerTool::kDocker, "magician"));
    EXPECT_EQ(cli.calls()[3], TagBack());
    EXPECT_EQ(host.env_file_writes, 1);
    EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
    EXPECT_EQ(ports.probes, 0);
  }
}

// The old container failed to stop, so it still runs: the reference is
// restored, nothing is started, and its health decides (updater.rs:237-257).
TEST(MagicanContainerUpdate, AFailedStopWaitsForTheUntouchedBackend) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0), Exited(0), Exited(0, RunningOutput()),
                   Exited(1, KeyBearingOutput(), KeyBearingOutput()),
                   Exited(0), Exited(0, RunningOutput())});
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kAwaitingRecoveryHealth);
  EXPECT_EQ(progress.state.update_error,
            "Stopping the old container failed (exit 1)");
  EXPECT_EQ(progress.state.rollback_tag, kRollbackTag);
  EXPECT_TRUE(progress.state.was_active);
  EXPECT_TRUE(progress.state.touched);
  EXPECT_FALSE(progress.state.removed);
  ASSERT_EQ(cli.calls().size(), 6u);
  EXPECT_EQ(cli.calls()[4], TagBack());
  EXPECT_EQ(cli.calls()[5], InspectArgs(ContainerTool::kDocker, "magician"));
  // Its environment holds the keys: a fixed text, never the CLI's.
  EXPECT_EQ(progress.state.update_error.find("sk-"), std::string::npos);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// Stopped by the update, then failed to be removed: the previous container
// itself is started again (updater.rs:252-253).
TEST(MagicanContainerUpdate, AFailedRemovalStartsThePreviousContainerAgain) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0), Exited(0), Exited(0, RunningOutput()), Exited(0),
                   Exited(2, KeyBearingOutput(), KeyBearingOutput()), Exited(0),
                   Exited(0, RunningOutput("exited")), Exited(0)});
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kAwaitingRecoveryHealth);
  EXPECT_EQ(progress.state.update_error,
            "Removing the old container failed (exit 2)");
  EXPECT_FALSE(progress.state.removed);
  ASSERT_EQ(cli.calls().size(), 8u);
  EXPECT_EQ(cli.calls()[5], TagBack());
  EXPECT_EQ(cli.calls()[6], InspectArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(cli.calls()[7], (Args{"start", kOldContainerId}));
  EXPECT_EQ(host.env_file_writes, 1);
}

// A container that was stopped before the update and still is needs nothing
// started: it is as it was, and no health is waited for (updater.rs:255,
// 262).
TEST(MagicanContainerUpdate, AContainerStoppedBeforeTheUpdateStaysStopped) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ContainerRecord stopped = Running();
  stopped.status = ContainerStatus::kStopped;
  const std::string exited = RunningOutput("exited");
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0), Exited(0), Exited(0, exited), Exited(2),
                   Exited(0), Exited(0, exited)});
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), stopped,
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_EQ(progress.answer,
            base::unexpected(std::string(
                "Backend update failed: Removing the old container failed "
                "(exit 2). Restored the previous version.")));
  ASSERT_EQ(cli.calls().size(), 6u);
  EXPECT_EQ(cli.calls()[3], (Args{"rm", kOldContainerId}));
  EXPECT_EQ(cli.calls()[4], TagBack());
}

// The new backend could not be created after the removal: the previous one
// is recreated from the restored reference, and its health decides. That
// create has no port pre-flight, as Tauri's rt.start (updater.rs:250-251).
TEST(MagicanContainerUpdate, AFailedCreateRecreatesThePreviousBackend) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(
      ContainerTool::kDocker,
      {Exited(0), Exited(0), Exited(0, RunningOutput()), Exited(0), Exited(0),
       Exited(125, KeyBearingOutput(), KeyBearingOutput()), Exited(0),
       Exited(1, "", "Error: No such container: magician"), Exited(0),
       Exited(0, base::StrCat({"running|", kImage,
                               "|recovered|sha256:old|restored-id|",
                               "$UPDATE_LABEL\n"}))});
  const ContainerUpdateProgress progress = StartContainerUpdate(
      cli, host, ports, RuntimeConfig(), DefaultCreate(), Running(),
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kAwaitingRecoveryHealth);
  EXPECT_EQ(progress.state.update_error, "Container create failed (exit 125)");
  EXPECT_TRUE(progress.state.removed);
  ASSERT_EQ(cli.calls().size(), 10u);
  EXPECT_EQ(cli.calls()[6], TagBack());
  EXPECT_EQ(cli.calls()[7], InspectArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(cli.calls()[8].front(), "run");
  EXPECT_EQ(host.env_file_writes, 2);
  EXPECT_EQ(host.keyring_calls, 2);
  EXPECT_EQ(ports.probes, 1);
  EXPECT_EQ(host.pauses,
            (std::vector<base::TimeDelta>{base::Milliseconds(500)}));
  ExpectNoValueOnArgv(cli);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// The new backend failed its health wait (updater.rs:223, 226-228):
// restored() removes it and recreates the previous one.
TEST(MagicanContainerUpdate, AFailedHealthWaitRollsBackToThePreviousImage) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0), Exited(0, ReplacementOutput()), Exited(0),
                   Exited(0), Exited(0),
                   Exited(0, base::StrCat({"running|", kImage,
                                           "|recovered|sha256:old|restored-id|",
                                           "$UPDATE_LABEL\n"}))});
  ContainerUpdateProgress awaited = AwaitedHealth();
  const ContainerUpdateProgress progress = RecoverContainerUpdate(
      cli, host, DefaultCreate(), std::move(awaited.state),
      "Health check timed out after 120s",
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kAwaitingRecoveryHealth);
  EXPECT_EQ(progress.state.update_error,
            "Health check timed out after 120s");
  EXPECT_EQ(progress.state.rollback_tag, kRollbackTag);
  ASSERT_EQ(cli.calls().size(), 6u);
  EXPECT_EQ(cli.calls()[0], TagBack());
  EXPECT_EQ(cli.calls()[1], InspectArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(cli.calls()[2], (Args{"stop", kNewContainerId}));
  EXPECT_EQ(cli.calls()[3], (Args{"rm", kNewContainerId}));
  EXPECT_EQ(cli.calls()[4].front(), "run");
  EXPECT_EQ(ports.probes, 0);
  EXPECT_TRUE(host.pauses.empty());
  ExpectNoValueOnArgv(cli);
  EXPECT_TRUE(base::IsDirectoryEmpty(host.run_dir.GetPath()));
}

// The container there now is not the configured image's: not ours to remove
// (updater.rs:238-241).
TEST(MagicanContainerUpdate, RecoveryLeavesAnotherImagesContainer) {
  FakeCreateHost host;
  ScriptedCli cli(
      ContainerTool::kDocker,
      {Exited(0), Exited(0, ReplacementOutput("operator", "other-container"))});
  ContainerUpdateProgress awaited = AwaitedHealth();
  const ContainerUpdateProgress progress = RecoverContainerUpdate(
      cli, host, DefaultCreate(), std::move(awaited.state),
      "Health check timed out after 120s",
      [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  ASSERT_FALSE(progress.answer.has_value());
  EXPECT_EQ(progress.answer,
            base::unexpected(
                std::string("Backend update failed: Health check timed out "
                            "after 120s. Recovery also failed: A different "
                            "backend container appeared during the update. "
                            "Previous image: ") +
                kRollbackTag));
  EXPECT_EQ(cli.calls().size(), 2u);
}

// A step of the recovery that fails ends in Tauri's third sentence, with the
// step's fixed text: the container's environment holds the keys.
TEST(MagicanContainerUpdate, AFailedRecoveryNamesThePreviousImageAndNoKey) {
  FakeCreateHost host;
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0), Exited(0, ReplacementOutput()),
                   Exited(1, KeyBearingOutput(), KeyBearingOutput())});
  ContainerUpdateProgress awaited = AwaitedHealth();
  const ContainerUpdateProgress progress = RecoverContainerUpdate(
      cli, host, DefaultCreate(), std::move(awaited.state),
      "Health check timed out after 120s",
      [] { return ReadBothKeys(); });
  ASSERT_FALSE(progress.answer.has_value());
  EXPECT_EQ(progress.answer.error(),
            std::string("Backend update failed: Health check timed out after "
                        "120s. Recovery also failed: Stopping the updated "
                        "container failed (exit 1). Previous image: ") +
                kRollbackTag);
  ASSERT_EQ(cli.calls().size(), 3u);
  EXPECT_EQ(cli.calls()[2], (Args{"stop", kNewContainerId}));
  EXPECT_EQ(progress.answer.error().find("sk-open"), std::string::npos);
  EXPECT_EQ(progress.answer.error().find("OPENAI"), std::string::npos);
}

std::string AppleUpdateRecord(std::string_view digest,
                              std::string_view status,
                              std::string_view label = "") {
  return base::StrCat(
      {R"([{"status":")", status, R"(","configuration":{"creationDate":1234,)",
       R"("image":{"reference":")", kImage, R"(","descriptor":{"digest":")",
       digest, R"("}},"labels":{")", kContainerUpdateLabel, R"(":")", label,
       R"("}}}])"});
}

constexpr char kAppleOldDigest[] =
    "sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
constexpr char kAppleNewDigest[] =
    "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";

std::string AppleInspectedImage(std::string_view digest) {
  return base::StrCat(
      {R"([{"configuration":{"descriptor":{"digest":")", digest, R"("}}}])"});
}

TEST(MagicanContainerUpdate, AppleRefusesAMovedTagBeforeThePull) {
  FakeCreateHost host;
  RecordingPorts ports({});
  ScriptedCli cli(ContainerTool::kAppleContainer,
                  {Exited(0, AppleInspectedImage(kAppleNewDigest))});
  const auto previous = ParseAppleRecord(
      "magician", AppleUpdateRecord(kAppleOldDigest, "running"));
  ASSERT_TRUE(previous.has_value());
  const auto progress =
      StartContainerUpdate(cli, host, ports, RuntimeConfig(), DefaultCreate(),
                           *previous, [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_FALSE(progress.answer.has_value());
  EXPECT_EQ(cli.calls(), (std::vector<Args>{{"image", "inspect", kImage}}));
}

TEST(MagicanContainerUpdate, AppleChecksTheSavedDescriptorBeforePulling) {
  FakeCreateHost host;
  host.program = base::FilePath("/opt/homebrew/bin/container");
  RecordingPorts ports({});
  const std::string record = AppleUpdateRecord(kAppleOldDigest, "running");
  const auto previous = ParseAppleRecord("magician", record);
  ASSERT_TRUE(previous.has_value());
  const std::string image = AppleInspectedImage(kAppleOldDigest);
  ScriptedCli cli(
      ContainerTool::kAppleContainer,
      {Exited(0, image), Exited(0), Exited(0), Exited(0, image), Exited(0),
       Exited(0), Exited(0), Exited(0, "host.container.internal\n"),
       Exited(0, record), Exited(0),
       Exited(0, AppleUpdateRecord(kAppleOldDigest, "stopped")), Exited(0),
       Exited(0),
       Exited(0,
              AppleUpdateRecord(kAppleNewDigest, "running", "$UPDATE_LABEL"))});
  const ContainerUpdateProgress progress =
      StartContainerUpdate(cli, host, ports, RuntimeConfig(), DefaultCreate(),
                           *previous, [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kAwaitingHealth);
  EXPECT_EQ(progress.state.health_target.image_id, kAppleNewDigest);
  ASSERT_EQ(cli.calls().size(), 14u);
  EXPECT_EQ(cli.calls()[0], (Args{"image", "inspect", kImage}));
  EXPECT_EQ(cli.calls()[2], (Args{"image", "tag", kImage, kRollbackTag}));
  EXPECT_EQ(cli.calls()[3], (Args{"image", "inspect", kRollbackTag}));
  EXPECT_EQ(cli.calls()[5], (Args{"image", "pull", kImage}));
  EXPECT_EQ(cli.calls()[9], (Args{"stop", "magician"}));
  EXPECT_EQ(cli.calls()[11], (Args{"rm", "magician"}));
  EXPECT_EQ(cli.calls()[12].front(), "run");
  ExpectNoValueOnArgv(cli);
}

constexpr char kManagedPublishes[] =
    R"({"3002/tcp":[{"HostIp":"127.0.0.1","HostPort":"3002"}],)"
    R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})";

TEST(MagicanContainerUpdate, PreflightOccupantIsNeverStoppedByRecovery) {
  FakeCreateHost host;
  RecordingPorts ports({PortConflict(3002, {})});
  const std::string occupant = ReplacementOutput("operator", "other-container");
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0), Exited(0), Exited(0, RunningOutput()), Exited(0),
                   Exited(0), Exited(0, occupant), Exited(0, kManagedPublishes),
                   Exited(0), Exited(0, occupant)});
  const auto progress =
      StartContainerUpdate(cli, host, ports, RuntimeConfig(), DefaultCreate(),
                           Running(), [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_FALSE(progress.answer.has_value());
  ASSERT_EQ(cli.calls().size(), 9u);
  EXPECT_EQ(cli.calls()[3], (Args{"stop", kOldContainerId}));
  EXPECT_EQ(cli.calls()[4], (Args{"rm", kOldContainerId}));
  EXPECT_EQ(cli.calls()[7], TagBack());
  EXPECT_EQ(cli.calls()[8], InspectArgs(ContainerTool::kDocker, "magician"));
}

TEST(MagicanContainerUpdate, RefusesADifferentOriginBeforeChangingTheTag) {
  FakeCreateHost host;
  RecordingPorts ports({});
  RuntimeConfig config;
  config.engine_base_url = "http://127.0.0.1:4000";
  ScriptedCli cli(ContainerTool::kDocker, {});
  const auto progress =
      StartContainerUpdate(cli, host, ports, config, DefaultCreate(), Running(),
                           [] { return ReadBothKeys(); });
  EXPECT_EQ(progress.step, ContainerUpdateStep::kFinished);
  EXPECT_FALSE(progress.answer.has_value());
  EXPECT_TRUE(cli.calls().empty());
}

TEST(MagicanContainerUpdate,
     SettlementProbesTheReplacementThenItsPublishedPorts) {
  FakeCreateHost host;
  ScriptedCli cli(
      ContainerTool::kDocker,
      {Exited(0, ReplacementOutput()), Exited(0, "200"),
       Exited(0, kManagedPublishes), Exited(0, ReplacementOutput())});
  EXPECT_TRUE(SettleContainerUpdate(cli, host, RuntimeConfig(), DefaultCreate(),
                                    AwaitedHealth(),
                                    [] { return ReadBothKeys(); })
                  .has_value());
  ASSERT_EQ(cli.calls().size(), 4u);
  EXPECT_EQ(cli.calls()[1][0], "exec");
  EXPECT_EQ(cli.calls()[1][1], kNewContainerId);
  EXPECT_EQ(cli.calls()[1].back(), "http://127.0.0.1:3002/health");
}

TEST(MagicanContainerUpdate, LostReplacementRestoresTagWithoutAnotherTask) {
  FakeCreateHost host;
  const std::string occupant = ReplacementOutput("operator", "other-container");
  ScriptedCli cli(ContainerTool::kDocker,
                  {Exited(0, occupant), Exited(0), Exited(0, occupant)});
  const auto result =
      SettleContainerUpdate(cli, host, RuntimeConfig(), DefaultCreate(),
                            AwaitedHealth(), [] { return ReadBothKeys(); });
  EXPECT_FALSE(result.has_value());
  ASSERT_EQ(cli.calls().size(), 3u);
  EXPECT_EQ(cli.calls()[1], TagBack());
  EXPECT_EQ(cli.calls()[2], InspectArgs(ContainerTool::kDocker, "magician"));
}

}  // namespace
}  // namespace magican::runtime
