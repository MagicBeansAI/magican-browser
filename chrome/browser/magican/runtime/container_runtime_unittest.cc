// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_runtime.h"

#include <algorithm>
#include <array>
#include <deque>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_writer.h"
#include "base/strings/strcat.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace magican::runtime {
namespace {

using Args = std::vector<std::string>;

// The fields the update reads from the Docker container record.
constexpr char kDockerFormat[] =
    "{{.State.Status}}|{{.Config.Image}}|{{.Created}}|{{.Image}}|{{.Id}}|"
    "{{with .Config.Labels}}"
    "{{index . \"ai.magicbeans.magican.backend-update\"}}{{end}}";

ToolResult Exited(int code, std::string out = "", std::string err = "") {
  ToolResult result;
  result.launched = true;
  result.exit_code = code;
  result.out = std::move(out);
  result.err = std::move(err);
  return result;
}

// Answers from a script and records each argv.
class FakeCli : public ContainerCli {
 public:
  FakeCli(ContainerTool tool, std::deque<ToolResult> results);
  ~FakeCli() override;

  ContainerTool tool() const override;
  ToolResult Run(const Args& args, base::TimeDelta timeout) override;

  const std::vector<Args>& calls() const { return calls_; }

 private:
  const ContainerTool tool_;
  std::deque<ToolResult> results_;
  std::vector<Args> calls_;
};

FakeCli::FakeCli(ContainerTool tool, std::deque<ToolResult> results)
    : tool_(tool), results_(std::move(results)) {}

FakeCli::~FakeCli() = default;

ContainerTool FakeCli::tool() const {
  return tool_;
}

ToolResult FakeCli::Run(const Args& args, base::TimeDelta timeout) {
  calls_.push_back(args);
  if (results_.empty()) {
    ADD_FAILURE() << "unexpected container CLI call";
    return {};
  }
  ToolResult next = std::move(results_.front());
  results_.pop_front();
  return next;
}

constexpr char kDockerBackend[] =
    "/Applications/Docker.app/Contents/MacOS/com.docker.backend";

// A conflict on `port` held by one process, as lsof and the kernel name it.
PortConflict HeldBy(uint16_t port,
                    uint32_t pid,
                    std::string_view executable = "/usr/local/bin/node",
                    std::optional<std::string> app_name = std::nullopt) {
  PortHolder holder(pid);
  holder.executable = base::FilePath(executable);
  holder.app_name = std::move(app_name);
  return PortConflict(port, {holder});
}

// What RunCommand reads for free_ports: magician.toml loaded, naming
// `name`, in the container placement (the defaults manage the stack).
RuntimeFacts ManagedFacts(std::string name = "magician") {
  RuntimeFacts facts;
  facts.config_loads = true;
  facts.config.container_name = std::move(name);
  return facts;
}

// The same in the native placement (an install of the native runtime) or
// the external one (MAGICIAN_DESKTOP_MANAGE_RUNTIME off).
RuntimeFacts UnmanagedFacts(Placement placement,
                            std::string name = "magician") {
  RuntimeFacts facts = ManagedFacts(std::move(name));
  if (placement == Placement::kNative) {
    facts.installed_by_desktop = true;
  } else {
    facts.env_manage = false;
  }
  return facts;
}

class FakePorts : public PortOps {
 public:
  FakePorts(PortConflicts conflicts, std::vector<uint16_t> still_blocked);
  ~FakePorts() override;

  PortConflicts Check(base::span<const ContainerPublish> publishes) override;
  std::vector<uint16_t> Free(base::span<const PortConflict> conflicts) override;
  std::optional<BlockedPort> FirstNotFree(
      base::span<const ContainerPublish> publishes) override;
  std::optional<uint16_t> FirstUnknown(
      base::span<const ContainerPublish> publishes) override;
  PortProbe ProbeLoopback(uint16_t port) override;

  // The port FirstNotFree answers held: by default the first conflict's
  // port, as the in-process probe finds a port that Check then reports.
  std::optional<uint16_t> first_in_use;
  // The port no probe can check (C1, 3 Dec 00:05): FirstUnknown answers
  // it, and FirstNotFree answers it kUnknown before any held port.
  std::optional<uint16_t> first_unknown;
  // A port only FirstNotFree answers kUnknown: one that fails after the
  // check before a stop or rm.
  std::optional<uint16_t> preflight_unknown;
  // The ports another socket holds exactly on 127.0.0.1.
  std::vector<uint16_t> loopback_held;
  // The ports whose 127.0.0.1 probe cannot tell.
  std::vector<uint16_t> loopback_unknown;
  int checks = 0;
  int probes = 0;
  int unknown_probes = 0;
  std::vector<uint16_t> checked_ports;
  std::vector<uint16_t> probed_ports;
  std::vector<ContainerPublish> probed_publishes;
  std::vector<uint16_t> loopback_probed;
  std::vector<uint16_t> freed_ports;

 private:
  const PortConflicts conflicts_;
  const std::vector<uint16_t> still_blocked_;
};

FakePorts::FakePorts(PortConflicts conflicts,
                     std::vector<uint16_t> still_blocked)
    : conflicts_(std::move(conflicts)),
      still_blocked_(std::move(still_blocked)) {
  if (!conflicts_.empty()) {
    first_in_use = conflicts_.front().port;
  }
}

FakePorts::~FakePorts() = default;

std::optional<BlockedPort> FakePorts::FirstNotFree(
    base::span<const ContainerPublish> publishes) {
  ++probes;
  probed_publishes.assign(publishes.begin(), publishes.end());
  probed_ports.clear();
  for (const ContainerPublish& publish : publishes) {
    probed_ports.push_back(publish.host_port);
  }
  if (std::optional<uint16_t> unknown =
          first_unknown ? first_unknown : preflight_unknown) {
    return BlockedPort{.port = *unknown, .probe = PortProbe::kUnknown};
  }
  if (first_in_use) {
    return BlockedPort{.port = *first_in_use, .probe = PortProbe::kHeld};
  }
  return std::nullopt;
}

std::optional<uint16_t> FakePorts::FirstUnknown(
    base::span<const ContainerPublish> publishes) {
  ++unknown_probes;
  return first_unknown;
}

PortConflicts FakePorts::Check(base::span<const ContainerPublish> publishes) {
  ++checks;
  checked_ports.clear();
  for (const ContainerPublish& publish : publishes) {
    checked_ports.push_back(publish.host_port);
  }
  return conflicts_;
}

std::vector<uint16_t> FakePorts::Free(
    base::span<const PortConflict> conflicts) {
  for (const PortConflict& conflict : conflicts) {
    freed_ports.push_back(conflict.port);
  }
  return still_blocked_;
}

PortProbe FakePorts::ProbeLoopback(uint16_t port) {
  loopback_probed.push_back(port);
  if (std::ranges::contains(loopback_unknown, port)) {
    return PortProbe::kUnknown;
  }
  return std::ranges::contains(loopback_held, port) ? PortProbe::kHeld
                                                    : PortProbe::kFree;
}

TEST(MagicanContainerRuntime, AppleContainerNeedsAppleSiliconAndMacOS26) {
  EXPECT_EQ(DetectContainerTool(true, 26), ContainerTool::kAppleContainer);
  EXPECT_EQ(DetectContainerTool(true, 27), ContainerTool::kAppleContainer);
  EXPECT_EQ(DetectContainerTool(true, 25), ContainerTool::kDocker);
  EXPECT_EQ(DetectContainerTool(false, 27), ContainerTool::kDocker);
  EXPECT_EQ(ContainerToolName(ContainerTool::kAppleContainer),
            "Apple Container");
  EXPECT_EQ(ContainerToolName(ContainerTool::kDocker), "Docker");
}

TEST(MagicanContainerRuntime, ProgramsResolveAsTauriDoes) {
  const auto nothing = [](const base::FilePath&) { return false; };
  const auto only = [](const char* wanted) {
    return
        [wanted](const base::FilePath& path) { return path.value() == wanted; };
  };
  EXPECT_EQ(ResolveToolProgram(ContainerTool::kDocker, std::nullopt,
                               only("/usr/local/bin/docker"), nothing),
            base::FilePath("/usr/local/bin/docker"));
  EXPECT_EQ(
      ResolveToolProgram(
          ContainerTool::kDocker, std::nullopt,
          only("/Applications/Docker.app/Contents/Resources/bin/docker"),
          nothing),
      base::FilePath("/Applications/Docker.app/Contents/Resources/bin/docker"));
  EXPECT_EQ(ResolveToolProgram(ContainerTool::kAppleContainer, std::nullopt,
                               only("/opt/homebrew/bin/container"), nothing),
            base::FilePath("/opt/homebrew/bin/container"));
  // PATH: relative and empty entries are skipped.
  EXPECT_EQ(ResolveToolProgram(ContainerTool::kDocker,
                               std::string("bin::/usr/bin:/opt/x/bin"), nothing,
                               only("/opt/x/bin/docker")),
            base::FilePath("/opt/x/bin/docker"));
  EXPECT_EQ(ResolveToolProgram(ContainerTool::kDocker, std::string("bin"),
                               nothing, only("bin/docker")),
            base::FilePath());
  EXPECT_EQ(ResolveToolProgram(ContainerTool::kAppleContainer, std::nullopt,
                               nothing, nothing),
            base::FilePath());
}

// C1, 3 Dec 03:30 (self x3fix-eacces r1 m5): the free_ports gate also
// finds a docker CLI in the per-user folders a GUI app's PATH lacks. The
// other callers' resolution is Tauri's and does not.
TEST(MagicanContainerRuntime, GateProgramsAlsoLiveInUserFolders) {
  const auto nothing = [](const base::FilePath&) { return false; };
  const auto only = [](const char* wanted) {
    return
        [wanted](const base::FilePath& path) { return path.value() == wanted; };
  };
  const base::FilePath home("/Users/someone");
  const std::optional<std::string> path_env("/usr/bin:/bin");
  for (const char* user_cli : {"/Users/someone/.docker/bin/docker",
                               "/Users/someone/.orbstack/bin/docker",
                               "/Users/someone/.rd/bin/docker"}) {
    EXPECT_EQ(ResolveGateProgram(ContainerTool::kDocker, home, path_env,
                                 nothing, only(user_cli)),
              base::FilePath(user_cli));
    EXPECT_EQ(ResolveToolProgram(ContainerTool::kDocker, path_env, nothing,
                                 only(user_cli)),
              base::FilePath());
  }
  // The folders are read only when the usual resolution finds nothing, so
  // the gate asks the CLI the other callers use.
  const auto any_file = [](const base::FilePath&) { return true; };
  EXPECT_EQ(ResolveGateProgram(ContainerTool::kDocker, home, path_env, any_file,
                               any_file),
            base::FilePath("/opt/homebrew/bin/docker"));
  EXPECT_EQ(ResolveGateProgram(ContainerTool::kDocker, home, path_env, nothing,
                               any_file),
            base::FilePath("/usr/bin/docker"));
  EXPECT_EQ(ResolveGateProgram(ContainerTool::kDocker, home, std::nullopt,
                               nothing, any_file),
            base::FilePath("/Users/someone/.docker/bin/docker"));
  // Apple container has no per-user folder; an empty home has none.
  EXPECT_EQ(ResolveGateProgram(ContainerTool::kAppleContainer, home,
                               std::nullopt, nothing, any_file),
            base::FilePath());
  EXPECT_EQ(ResolveGateProgram(ContainerTool::kDocker, base::FilePath(),
                               std::nullopt, nothing, any_file),
            base::FilePath());
}

TEST(MagicanContainerRuntime, ArgvIsTauris) {
  EXPECT_EQ(InspectArgs(ContainerTool::kDocker, "magician"),
            (Args{"inspect", "--format", kDockerFormat, "magician"}));
  EXPECT_EQ(InspectArgs(ContainerTool::kAppleContainer, "magician"),
            (Args{"inspect", "magician"}));
  // Not Tauri's: the free_ports gate asks only for a container (self
  // c1-2050 r1 m2). Apple container's inspect already does.
  EXPECT_EQ(
      GateInspectArgs(ContainerTool::kDocker, "magician"),
      (Args{"container", "inspect", "--format", kDockerFormat, "magician"}));
  EXPECT_EQ(GateInspectArgs(ContainerTool::kAppleContainer, "magician"),
            (Args{"inspect", "magician"}));
  EXPECT_EQ(StartExistingArgs("magician"), (Args{"start", "magician"}));
  EXPECT_EQ(StopArgs("magician"), (Args{"stop", "magician"}));
  // tag_image (docker.rs:384-388, apple.rs:408-413).
  EXPECT_EQ(TagArgs(ContainerTool::kDocker, "img:1", "magician:previous-abc"),
            (Args{"tag", "img:1", "magician:previous-abc"}));
  EXPECT_EQ(
      TagArgs(ContainerTool::kAppleContainer, "img:1", "magician:previous-abc"),
      (Args{"image", "tag", "img:1", "magician:previous-abc"}));
  EXPECT_EQ(HostRelayArgs("magician", "print(1)"),
            (Args{"exec", "--interactive", "magician", "/usr/bin/python3", "-u",
                  "-c", "print(1)"}));
  // A name with spaces or dashes stays one argument.
  EXPECT_EQ(StopArgs("-x y"), (Args{"stop", "-x y"}));
}

TEST(MagicanContainerRuntime, DockerInspectStates) {
  EXPECT_EQ(ParseDockerInspect("running|img|2026\n"),
            ContainerStatus::kRunning);
  EXPECT_EQ(ParseDockerInspect(" restarting |img"),
            ContainerStatus::kRestarting);
  EXPECT_EQ(ParseDockerInspect("exited|img|x"), ContainerStatus::kStopped);
  EXPECT_EQ(ParseDockerInspect("dead"), ContainerStatus::kStopped);
  EXPECT_EQ(ParseDockerInspect("created|img"), ContainerStatus::kStopped);
  EXPECT_EQ(ParseDockerInspect(""), ContainerStatus::kStopped);
}

TEST(MagicanContainerRuntime, AppleInspectStates) {
  EXPECT_EQ(ParseAppleInspect(
                "n", R"([{"status":{"state":"running","networks":[]}}])"),
            ContainerStatus::kRunning);
  EXPECT_EQ(ParseAppleInspect("n", R"({"status":"running"})"),
            ContainerStatus::kRunning);
  EXPECT_EQ(ParseAppleInspect("n", R"({"status":{"state":"stopped"}})"),
            ContainerStatus::kStopped);
  EXPECT_EQ(ParseAppleInspect("n", R"({"State":{"Status":"exited"}})"),
            ContainerStatus::kStopped);
  EXPECT_EQ(ParseAppleInspect("n", R"({"state":{"status":"restarting"}})"),
            ContainerStatus::kRestarting);
  // Unknown output never authorizes a start or a replacement, and its error
  // is a fixed text (X3 I1).
  const base::expected<ContainerStatus, std::string> unknown =
      base::unexpected(std::string("Unknown Apple Container state for n"));
  EXPECT_EQ(ParseAppleInspect("n", "{}"), unknown);
  EXPECT_EQ(ParseAppleInspect("n", R"({"status":{"state":"fut\nure"}})"),
            unknown);
  EXPECT_EQ(ParseAppleInspect("n", "[]"), unknown);
  EXPECT_EQ(ParseAppleInspect("n", "not json"),
            base::unexpected(
                std::string("Failed to parse container inspect JSON for 'n'")));
}

// X3 I1: `container inspect` describes the managed container, whose
// environment holds the API keys. Whatever its output holds (a key-like
// state, the environment, an image name or a created time), none of it
// reaches the error, through the parser or InspectContainer.
TEST(MagicanContainerRuntime, AppleInspectOutputStaysOutOfErrors) {
  constexpr std::array<const char*, 3> kOutputs = {
      R"([{"status":{"state":"OPENAI_API_KEY=sk-test-0123456789abcdef"},)"
      R"("configuration":{"image":{"reference":"secret-image:1"},)"
      R"("initProcess":{"environment":["ANTHROPIC_API_KEY=sk-ant-x"]}},)"
      R"("created":"2026-12-02T12:25:00Z"}])",
      R"({"status":"sk-test-fedcba9876543210"})",
      R"({"State":{"Status":{"nested":"sk-test-0"}}})",
  };
  for (const char* out : kOutputs) {
    const base::expected<ContainerStatus, std::string> parsed =
        ParseAppleInspect("magician", out);
    ASSERT_FALSE(parsed.has_value()) << out;
    EXPECT_EQ(parsed.error(), "Unknown Apple Container state for magician");

    FakeCli cli(ContainerTool::kAppleContainer, {Exited(0, out)});
    const base::expected<ContainerStatus, std::string> inspected =
        InspectContainer(cli, "magician");
    ASSERT_FALSE(inspected.has_value()) << out;
    for (const char* leaked :
         {"sk-", "API_KEY", "secret-image", "2026-12-02", "nested"}) {
      EXPECT_EQ(inspected.error().find(leaked), std::string::npos)
          << inspected.error();
    }
  }
}

// The image update's record (container_update.h): Tauri's splitn(4, '|')
// of the one inspect, whole.
TEST(MagicanContainerRuntime, DockerRecordReadsAllFourFields) {
  ContainerRecord record = ParseDockerRecord(
      " running | ghcr.io/x/magician:latest |"
      " 2026-12-02T10:20:30.123456789Z | sha256:abc123\n");
  EXPECT_EQ(record.status, ContainerStatus::kRunning);
  EXPECT_EQ(record.image, "ghcr.io/x/magician:latest");
  EXPECT_EQ(record.created_at, "2026-12-02T10:20:30.123456789Z");
  EXPECT_EQ(record.image_id, "sha256:abc123");

  // An empty field stays a field, and an empty image id is Tauri's None.
  record = ParseDockerRecord("exited||2026|");
  EXPECT_EQ(record.status, ContainerStatus::kStopped);
  EXPECT_TRUE(record.image.empty());
  EXPECT_EQ(record.created_at, "2026");
  EXPECT_TRUE(record.image_id.empty());

  // The read parser also handles older, shorter records.
  record = ParseDockerRecord("running|img|x");
  EXPECT_EQ(record.status, ContainerStatus::kRunning);
  EXPECT_EQ(record.image, "img");
  EXPECT_EQ(record.created_at, "x");
  EXPECT_TRUE(record.image_id.empty());

  record = ParseDockerRecord("");
  EXPECT_EQ(record.status, ContainerStatus::kStopped);
  EXPECT_TRUE(record.image.empty());
  EXPECT_TRUE(record.created_at.empty());
}

TEST(MagicanContainerRuntime, AppleRecordKeepsTheImageAndTheCreationDate) {
  // Read the descriptor and creation time without copying the environment.
  const base::expected<ContainerRecord, std::string> record = ParseAppleRecord(
      "magician",
      R"([{"status":{"state":"running"},)"
      R"("configuration":{"image":{"reference":"ghcr.io/x/magician:latest",)"
      R"("descriptor":{"digest":"sha256:old"}},"creationDate":1234.25,)"
      R"("labels":{"ai.magicbeans.magican.backend-update":"update-1"},)"
      R"("initProcess":{"environment":[)"
      R"("OPENAI_API_KEY=sk-test-0123456789abcdef"]}},)"
      R"("created":"not the creation date",)"
      R"("Config":{"Image":"not the image"}}])");
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->status, ContainerStatus::kRunning);
  EXPECT_EQ(record->image, "ghcr.io/x/magician:latest");
  EXPECT_EQ(record->created_at, "1234.25");
  EXPECT_EQ(record->image_id, "sha256:old");
  EXPECT_EQ(record->update_label, "update-1");

  // Tauri's chains (apple.rs:448-459), each link once.
  struct Case {
    const char* out;
    const char* image;
    const char* created_at;
  };
  for (const Case& item : {
           Case{R"({"status":"running","created":"c1"})", "", "c1"},
           Case{R"({"status":"running","createdAt":"c2"})", "", "c2"},
           Case{R"({"status":"running","Created":"c3"})", "", "c3"},
           // An image object with no reference is not a reference: the chain
           // goes on.
           Case{R"({"status":"running","configuration":{"image":{"id":"no"}},)"
               R"("image":"img:6"})",
                "img:6", ""},
           Case{R"({"status":"stopped"})", "", ""},
       }) {
    SCOPED_TRACE(item.out);
    const base::expected<ContainerRecord, std::string> fallback =
        ParseAppleRecord("magician", item.out);
    ASSERT_TRUE(fallback.has_value());
    EXPECT_EQ(fallback->image, item.image);
    EXPECT_EQ(fallback->created_at, item.created_at);
    EXPECT_TRUE(fallback->image_id.empty());
  }
}

// X3 I1, for the record as for the status: `container inspect` describes the
// managed container, whose environment holds the API keys. Its refusals are
// fixed texts, and no byte of the output is in them.
TEST(MagicanContainerRuntime, AppleRecordErrorsStayFixed) {
  constexpr std::array<const char*, 3> kOutputs = {
      R"({"status":{"state":"OPENAI_API_KEY=sk-test-0123456789abcdef"},)"
      R"("configuration":{"image":{"reference":"secret-image:1"}},)"
      R"("created":"2026-12-02T12:25:00Z"})",
      R"({"status":"sk-test-fedcba9876543210","image":"secret-image:2"})",
      "sk-test-0123 not json",
  };
  for (const char* out : kOutputs) {
    SCOPED_TRACE(out);
    const base::expected<ContainerRecord, std::string> parsed =
        ParseAppleRecord("magician", out);
    ASSERT_FALSE(parsed.has_value());
    const bool json = std::string_view(out).starts_with("{");
    EXPECT_EQ(parsed.error(),
              json ? "Unknown Apple Container state for magician"
                   : "Failed to parse container inspect JSON for 'magician'");

    FakeCli cli(ContainerTool::kAppleContainer, {Exited(0, out)});
    const base::expected<ContainerRecord, std::string> read =
        ReadContainerRecord(cli, "magician");
    ASSERT_FALSE(read.has_value());
    EXPECT_EQ(read.error(), parsed.error());
  }
}

// One inspect for the whole record, read as InspectContainer reads a status:
// an inspect that says the container is missing is NotFound, and a CLI that
// cannot run is an error.
TEST(MagicanContainerRuntime, ReadContainerRecordUsesOneInspect) {
  FakeCli running(ContainerTool::kDocker,
                  {Exited(0, "running|img|x|sha256:1\n")});
  const base::expected<ContainerRecord, std::string> record =
      ReadContainerRecord(running, "magician");
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->status, ContainerStatus::kRunning);
  EXPECT_EQ(record->image, "img");
  EXPECT_EQ(record->created_at, "x");
  EXPECT_EQ(record->image_id, "sha256:1");
  EXPECT_EQ(running.calls(),
            (std::vector<Args>{{"inspect", "--format", kDockerFormat,
                                "magician"}}));

  FakeCli failed(ContainerTool::kDocker,
                 {Exited(1, "", "Error: No such container: magician")});
  const base::expected<ContainerRecord, std::string> missing =
      ReadContainerRecord(failed, "magician");
  ASSERT_TRUE(missing.has_value());
  EXPECT_EQ(missing->status, ContainerStatus::kNotFound);
  EXPECT_TRUE(missing->image.empty());
  EXPECT_TRUE(missing->created_at.empty());
  EXPECT_TRUE(missing->image_id.empty());

  FakeCli not_started(ContainerTool::kDocker, {ToolResult()});
  EXPECT_EQ(ReadContainerRecord(not_started, "magician"),
            base::unexpected(std::string(
                "Failed to inspect container: the program could not be "
                "started")));
  EXPECT_EQ(not_started.calls().size(), 1u);

  FakeCli apple(ContainerTool::kAppleContainer,
                {Exited(0, R"([{"status":"exited","configuration":)"
                             R"("image":{"reference":"img:2"},)"
                             R"("creationDate":"c"}])")});
  const base::expected<ContainerRecord, std::string> apple_record =
      ReadContainerRecord(apple, "magician");
  ASSERT_TRUE(apple_record.has_value());
  EXPECT_EQ(apple_record->status, ContainerStatus::kStopped);
  EXPECT_EQ(apple_record->image, "img:2");
  EXPECT_EQ(apple_record->created_at, "c");
  EXPECT_EQ(apple.calls(), (std::vector<Args>{{"inspect", "magician"}}));

  // As InspectContainer, an unknown state is a refusal.
  FakeCli unknown(ContainerTool::kAppleContainer,
                  {Exited(0, R"({"status":"sk-test-0123456789"})")});
  EXPECT_EQ(ReadContainerRecord(unknown, "magician"),
            base::unexpected(
                std::string("Unknown Apple Container state for magician")));
}

// The record reader's refusal for an inspect that does not say the container
// is missing (ContainerRecord has no equality).
void ExpectUnreadable(
    const base::expected<ContainerRecord, std::string>& record) {
  if (record.has_value()) {
    ADD_FAILURE() << "a record was read, status "
                  << static_cast<int>(record->status);
    return;
  }
  EXPECT_EQ(record.error(), kContainerRecordUnreadableError);
}

// InspectContainer reads every failed inspect as NotFound, as the status
// commands want. The record, which the update refuses or acts on, tells a
// missing container from a CLI that cannot answer, as Tauri's container_info
// did (docker.rs:310-328, apple.rs:351-373): "Install the managed backend"
// is no answer to a stopped Docker.
TEST(MagicanContainerRuntime, ARecordTellsAMissingContainerFromAFailingCli) {
  // Docker says so on any line of its stderr, for this container.
  for (const char* text :
       {"Error: No such container: magician\n",
        "Error response from daemon: No such container: magician\n",
        "Cannot connect to the Docker daemon\nError: No such object: "
        "magician\n"}) {
    SCOPED_TRACE(text);
    FakeCli missing(ContainerTool::kDocker, {Exited(1, "", text)});
    const base::expected<ContainerRecord, std::string> record =
        ReadContainerRecord(missing, "magician");
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->status, ContainerStatus::kNotFound);
    // No second call: the list is Apple Container's.
    EXPECT_EQ(missing.calls().size(), 1u);
  }

  // Another container's message is not this container's.
  FakeCli other(ContainerTool::kDocker,
                {Exited(1, "", "Error: No such container: xmagician\n")});
  ExpectUnreadable(ReadContainerRecord(other, "magician"));
  EXPECT_EQ(other.calls().size(), 1u);

  // Docker stopped. The status command's reading is as it was.
  const char* daemon_down =
      "Cannot connect to the Docker daemon at unix:///var/run/docker.sock. "
      "Is the docker daemon running?\n";
  FakeCli down(ContainerTool::kDocker, {Exited(1, "", daemon_down)});
  ExpectUnreadable(ReadContainerRecord(down, "magician"));
  EXPECT_EQ(down.calls().size(), 1u);
  FakeCli down_status(ContainerTool::kDocker, {Exited(1, "", daemon_down)});
  EXPECT_EQ(InspectContainer(down_status, "magician"),
            ContainerStatus::kNotFound);

  // Apple Container's inspect says nothing useful: its list is asked once,
  // and the container is missing when the list answers without it.
  FakeCli gone(ContainerTool::kAppleContainer,
               {Exited(1, "", "inspection failed\n"),
                Exited(0, "other-box\nthird\n")});
  const base::expected<ContainerRecord, std::string> listed =
      ReadContainerRecord(gone, "magician");
  ASSERT_TRUE(listed.has_value());
  EXPECT_EQ(listed->status, ContainerStatus::kNotFound);
  EXPECT_EQ(gone.calls(),
            (std::vector<Args>{{"inspect", "magician"},
                               {"list", "--all", "--quiet"}}));

  // There by the list, so the inspect failed for another reason.
  FakeCli present(ContainerTool::kAppleContainer,
                  {Exited(1, "", "x\n"), Exited(0, "magician\n")});
  ExpectUnreadable(ReadContainerRecord(present, "magician"));
  EXPECT_EQ(present.calls().size(), 2u);

  // Or the list cannot answer: a failure, or a timeout.
  FakeCli no_list(ContainerTool::kAppleContainer,
                  {Exited(1, "", "x\n"), Exited(1)});
  ExpectUnreadable(ReadContainerRecord(no_list, "magician"));
  EXPECT_EQ(no_list.calls().size(), 2u);
  ToolResult timed_out;
  timed_out.launched = true;
  timed_out.timed_out = true;
  FakeCli unanswered(ContainerTool::kAppleContainer,
                     {Exited(1, "", "x\n"), timed_out});
  ExpectUnreadable(ReadContainerRecord(unanswered, "magician"));
  EXPECT_EQ(unanswered.calls().size(), 2u);
}

TEST(MagicanContainerRuntime, StatusShapes) {
  RuntimeConfig config;
  config.container_image = "img:2";
  EXPECT_EQ(ContainerStatusFor(ContainerTool::kDocker,
                               {.status = ContainerStatus::kRunning}, config),
            base::DictValue()
                .Set("container_running", true)
                .Set("container_status", "Running")
                .Set("runtime_name", "Docker")
                .Set("image", "img:2")
                .Set("health", "checking")
                .Set("needs_setup", false)
                .Set("runtime_managed", true)
                .Set("exposed_on_network", false)
                .Set("lan_shared", false)
                .Set("status_text", base::Value()));
  EXPECT_EQ(ContainerStatusFor(ContainerTool::kAppleContainer,
                               {.status = ContainerStatus::kNotFound}, config),
            base::DictValue()
                .Set("container_running", false)
                .Set("container_status", "NotFound")
                .Set("runtime_name", "Apple Container")
                .Set("image", "img:2")
                .Set("health", "stopped")
                .Set("needs_setup", true)
                .Set("runtime_managed", true)
                .Set("exposed_on_network", false)
                .Set("lan_shared", false)
                .Set("status_text", base::Value()));
  EXPECT_EQ(ContainerStatusFor(std::nullopt, ManagedContainerStatus(), config),
            base::DictValue()
                .Set("container_running", false)
                .Set("container_status", "NoRuntime")
                .Set("runtime_name", "none")
                .Set("image", "img:2")
                .Set("health", "unknown")
                .Set("needs_setup", true)
                .Set("runtime_managed", true)
                .Set("exposed_on_network", false)
                .Set("lan_shared", false)
                .Set("status_text", base::Value()));
}

// C1, 2 Dec 20:50 (self c1-1530 r2 m2): a running container on every
// interface is "running (exposed on your network)", with the flag the page
// shows "Recreate on this Mac only (loopback)" for. Only a running one.
TEST(MagicanContainerRuntime, AnExposedRunningContainerSaysSo) {
  RuntimeConfig config;
  config.container_image = "img:2";
  const base::DictValue exposed = ContainerStatusFor(
      ContainerTool::kDocker,
      {.status = ContainerStatus::kRunning, .exposed_on_network = true},
      config);
  EXPECT_EQ(exposed.FindBool("container_running"), true);
  EXPECT_EQ(exposed.FindBool("exposed_on_network"), true);
  ASSERT_TRUE(exposed.FindString("status_text"));
  EXPECT_EQ(*exposed.FindString("status_text"),
            "running (exposed on your network)");
  EXPECT_EQ(*exposed.FindString("container_status"), "Running");
  // Self c1-2050 r1 m1: 127.0.0.1 taken beside it is said too; the flag
  // stays, so the page still offers the recreate.
  const base::DictValue taken =
      ContainerStatusFor(ContainerTool::kDocker,
                         {.status = ContainerStatus::kRunning,
                          .exposed_on_network = true,
                          .loopback_taken = true},
                         config);
  EXPECT_EQ(taken.FindBool("exposed_on_network"), true);
  ASSERT_TRUE(taken.FindString("status_text"));
  EXPECT_EQ(*taken.FindString("status_text"),
            "running (exposed on your network, and a port on this Mac is "
            "taken)");
  EXPECT_EQ(*taken.FindString("container_status"), "Running");
  for (ContainerStatus status :
       {ContainerStatus::kStopped, ContainerStatus::kRestarting,
        ContainerStatus::kNotFound}) {
    const base::DictValue other = ContainerStatusFor(
        ContainerTool::kDocker,
        {.status = status, .exposed_on_network = true, .loopback_taken = true},
        config);
    EXPECT_EQ(other.FindBool("exposed_on_network"), false);
    ASSERT_TRUE(other.Find("status_text"));
    EXPECT_TRUE(other.Find("status_text")->is_none());
  }
}

TEST(MagicanContainerRuntime, InspectFailuresAndNotFound) {
  FakeCli missing(ContainerTool::kDocker, {Exited(1, "", "No such object")});
  EXPECT_EQ(InspectContainer(missing, "magician"), ContainerStatus::kNotFound);

  ToolResult unlaunched;
  FakeCli absent(ContainerTool::kDocker, {unlaunched});
  EXPECT_FALSE(InspectContainer(absent, "magician").has_value());

  ToolResult hung = Exited(-1);
  hung.timed_out = true;
  FakeCli slow(ContainerTool::kAppleContainer, {hung});
  EXPECT_EQ(InspectContainer(slow, "magician"),
            base::unexpected(std::string(
                "Failed to inspect container: timed out after 30 seconds")));
}

// The published ports come from the CLI's structured output: Docker's
// template prints only them; Apple container's inspect has no template.
TEST(MagicanContainerRuntime, PublishedPortsArgvReadsOnlyThePorts) {
  EXPECT_EQ(PublishedPortsArgs(ContainerTool::kDocker, "magician"),
            (Args{"inspect", "--format", "{{json .NetworkSettings.Ports}}",
                  "magician"}));
  EXPECT_EQ(PublishedPortsArgs(ContainerTool::kAppleContainer, "magician"),
            (Args{"inspect", "magician"}));
}

TEST(MagicanContainerRuntime, DockerPublishedPortsMustCoverOurPublishes) {
  const std::array<ContainerPublish, 2> ours =
      ContainerPublishes(3002, 3003, /*expose_lan=*/false);
  // As `-p 127.0.0.1:3002:3002 -p 127.0.0.1:3003:3003` publishes them.
  EXPECT_EQ(ParseDockerPublishedPorts(
                R"({"3002/tcp":[{"HostIp":"127.0.0.1","HostPort":"3002"}],)"
                R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
                ours),
            PublishedPorts::kCovered);
  // A container created on every interface (Tauri's, or an earlier
  // build's) still serves 127.0.0.1.
  EXPECT_EQ(ParseDockerPublishedPorts(
                R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"3002"},)"
                R"({"HostIp":"::","HostPort":"3002"}],)"
                R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}],)"
                R"("8080/tcp":null})",
                ours),
            PublishedPorts::kCovered);
  // The ports changed since the create, a port only exposed, another
  // protocol, or a host address the browser does not reach.
  for (const char* out : {
           R"({"3002/tcp":[{"HostIp":"127.0.0.1","HostPort":"4002"}],)"
           R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
           R"({"3002/tcp":null,)"
           R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
           R"({"3002/udp":[{"HostIp":"127.0.0.1","HostPort":"3002"}],)"
           R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
           R"({"3002/tcp":[{"HostIp":"::1","HostPort":"3002"}],)"
           R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
           R"({"3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3002"}]})",
           "{}",
       }) {
    EXPECT_EQ(ParseDockerPublishedPorts(out, ours), PublishedPorts::kNotCovered)
        << out;
  }
  // A LAN publish needs every interface; loopback does not serve it.
  constexpr std::array<ContainerPublish, 1> kLan = {
      {{.host_port = 3002,
        .container_port = 3002,
        .address = PublishAddress::kAllInterfaces}}};
  EXPECT_EQ(
      ParseDockerPublishedPorts(
          R"({"3002/tcp":[{"HostIp":"127.0.0.1","HostPort":"3002"}]})", kLan),
      PublishedPorts::kNotCovered);
  EXPECT_EQ(ParseDockerPublishedPorts(
                R"({"3002/tcp":[{"HostIp":"","HostPort":"3002"}]})", kLan),
            PublishedPorts::kCovered);
  for (const char* out : {"", "null", "[]", "not json"}) {
    EXPECT_EQ(ParseDockerPublishedPorts(out, ours), PublishedPorts::kUnreadable)
        << out;
  }
}

TEST(MagicanContainerRuntime, ApplePublishedPortsMustCoverOurPublishes) {
  const std::array<ContainerPublish, 2> ours =
      ContainerPublishes(3002, 3003, /*expose_lan=*/false);
  EXPECT_EQ(
      ParseApplePublishedPorts(
          R"([{"status":{"state":"running"},"configuration":{)"
          R"("initProcess":{"environment":["OPENAI_API_KEY=sk-test-0"]},)"
          R"("publishedPorts":[)"
          R"({"hostAddress":"127.0.0.1","hostPort":3002,"containerPort":3002,)"
          R"("proto":"tcp"},)"
          R"({"hostAddress":"127.0.0.1","hostPort":3003,"containerPort":3003,)"
          R"("proto":"tcp"}]}}])",
          ours),
      PublishedPorts::kCovered);
  EXPECT_EQ(
      ParseApplePublishedPorts(R"({"configuration":{"publishedPorts":[)"
                               R"({"hostPort":3002,"containerPort":3002},)"
                               R"({"hostPort":3003,"containerPort":3003}]}})",
                               ours),
      PublishedPorts::kCovered);
  EXPECT_EQ(
      ParseApplePublishedPorts(R"({"configuration":{"publishedPorts":[)"
                               R"({"hostPort":13002,"containerPort":3002},)"
                               R"({"hostPort":3003,"containerPort":3003}]}})",
                               ours),
      PublishedPorts::kNotCovered);
  EXPECT_EQ(ParseApplePublishedPorts(
                R"({"configuration":{"publishedPorts":[)"
                R"({"hostPort":3002,"containerPort":3002,"proto":"udp"},)"
                R"({"hostPort":3003,"containerPort":3003}]}})",
                ours),
            PublishedPorts::kNotCovered);
  for (const char* out : {R"({"configuration":{}})", R"({"status":"running"})",
                          "[]", "[1]", "not json"}) {
    EXPECT_EQ(ParseApplePublishedPorts(out, ours), PublishedPorts::kUnreadable)
        << out;
  }
}

TEST(MagicanContainerRuntime, UnreadablePublishedPorts) {
  const std::array<ContainerPublish, 2> ours =
      ContainerPublishes(3002, 3003, /*expose_lan=*/false);
  FakeCli unused(ContainerTool::kDocker, {});
  EXPECT_EQ(ReadPublishedPorts(unused, "", ours).state,
            PublishedPorts::kUnreadable);
  EXPECT_TRUE(unused.calls().empty());
  FakeCli fails(ContainerTool::kDocker, {Exited(1, "{}")});
  EXPECT_EQ(ReadPublishedPorts(fails, "magician", ours).state,
            PublishedPorts::kUnreadable);
  ToolResult hung = Exited(-1);
  hung.timed_out = true;
  FakeCli slow(ContainerTool::kAppleContainer, {hung});
  EXPECT_EQ(ReadPublishedPorts(slow, "magician", ours).state,
            PublishedPorts::kUnreadable);
  FakeCli reads(ContainerTool::kDocker,
                {Exited(0, R"({"3002/tcp":[{"HostIp":"127.0.0.1",)"
                           R"("HostPort":"3002"}],"3003/tcp":[{"HostIp":)"
                           R"("127.0.0.1","HostPort":"3003"}]})")});
  const PublishedPortsRecord record =
      ReadPublishedPorts(reads, "magician", ours);
  EXPECT_EQ(record.state, PublishedPorts::kCovered);
  EXPECT_FALSE(record.exposed_on_network);
  EXPECT_TRUE(record.wildcard_only_ports.empty());
  ASSERT_EQ(reads.calls().size(), 1u);
  EXPECT_EQ(reads.calls()[0],
            PublishedPortsArgs(ContainerTool::kDocker, "magician"));
}

TEST(MagicanContainerRuntime, FailuresShowTheFirstStderrLineOnly) {
  // Only for steps that never touch the managed container, such as the pull.
  const Args pull = {"pull", "img"};
  EXPECT_EQ(ToolCommandFailure(ContainerTool::kDocker, pull,
                               Exited(1, "out", "\nError: boom\nsecret\n"),
                               kContainerCommandTimeout),
            "`docker pull img` failed (exit 1): Error: boom");
  ToolResult hung = Exited(-1);
  hung.timed_out = true;
  EXPECT_EQ(ToolCommandFailure(ContainerTool::kAppleContainer, pull, hung,
                               kContainerCommandTimeout),
            "`container pull img` timed out after 120 seconds");
  EXPECT_EQ(ToolCommandFailure(ContainerTool::kDocker, pull, ToolResult(),
                               kContainerCommandTimeout),
            "Failed to execute `docker pull img`: the program could not be "
            "started");
}

// A create a test does not expect.
ContainerResult NoCreate() {
  ADD_FAILURE() << "unexpected create";
  return base::ok();
}

// Docker's published ports of the managed container, as `-p
// 127.0.0.1:3002:3002 -p 127.0.0.1:3003:3003` publishes them.
constexpr char kOurDockerPorts[] =
    R"({"3002/tcp":[{"HostIp":"127.0.0.1","HostPort":"3002"}],)"
    R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})";

// Self c1-1530 r1 I1: a running container whose own record publishes the
// configured ports is already running. No lsof, no probe, no conflict.
TEST(MagicanContainerRuntime, StartRunningIsANoOp) {
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)});
  FakePorts ports({}, {});
  const ContainerStartResult start = StartContainer(cli, {}, ports, &NoCreate);
  EXPECT_TRUE(start.result.has_value());
  EXPECT_TRUE(start.already_running);
  EXPECT_FALSE(start.port_conflict.has_value());
  ASSERT_EQ(cli.calls().size(), 2u);
  EXPECT_EQ(cli.calls()[1],
            PublishedPortsArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(ports.checks, 0);
  EXPECT_EQ(ports.probes, 0);
}

// Self c1-1530 r1 I1: whoever listens on the ports (OrbStack's helper, or
// a forwarder no list knows), the running container's own record decides.
// Its listeners are never reported, and nothing is offered for freeing.
TEST(MagicanContainerRuntime, StartRunningOnAnyForwarderIsAlreadyRunning) {
  constexpr char kOrbStack[] =
      "/Applications/OrbStack.app/Contents/Frameworks/OrbStack Helper.app/"
      "Contents/MacOS/OrbStack Helper";
  for (const PortConflicts& held : {
           PortConflicts{HeldBy(3002, 10, kOrbStack, "OrbStack"),
                         HeldBy(3003, 10, kOrbStack, "OrbStack")},
           PortConflicts{HeldBy(3002, 12, "/usr/local/bin/gvproxy"),
                         PortConflict(3003, {})},
       }) {
    FakeCli cli(ContainerTool::kDocker,
                {Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)});
    FakePorts ports(held, {});
    const ContainerStartResult start =
        StartContainer(cli, {}, ports, &NoCreate);
    EXPECT_TRUE(start.result.has_value());
    EXPECT_TRUE(start.already_running);
    EXPECT_FALSE(start.port_conflict.has_value());
    EXPECT_EQ(cli.calls().size(), 2u);
    EXPECT_EQ(ports.checks, 0);
    EXPECT_EQ(ports.probes, 0);
    EXPECT_TRUE(ports.freed_ports.empty());
  }
}

// Self c1-1530 r1 I1: a running container that publishes other ports than
// the configured ones (the config changed since its create), or whose
// ports cannot be read, gets a fixed text: no holder, no `port-conflict`.
TEST(MagicanContainerRuntime, StartRunningWithOtherPortsAsksForARestart) {
  RuntimeConfig moved;
  moved.magician_port = 4002;
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)});
  FakePorts ports(
      {HeldBy(4002, 11, "/Applications/Other.app/Contents/MacOS/o", "Other")},
      {});
  const ContainerStartResult start =
      StartContainer(cli, moved, ports, &NoCreate);
  EXPECT_EQ(start.result,
            base::unexpected(std::string(kRunningWithOtherPortsError)));
  EXPECT_FALSE(start.already_running);
  EXPECT_FALSE(start.port_conflict.has_value());
  EXPECT_EQ(cli.calls().size(), 2u);
  EXPECT_EQ(ports.checks, 0);
  EXPECT_TRUE(ports.freed_ports.empty());

  FakeCli unreadable(ContainerTool::kAppleContainer,
                     {Exited(0, R"({"status":{"state":"running"}})"),
                      Exited(0, R"({"status":{"state":"running"}})")});
  FakePorts unused({}, {});
  const ContainerStartResult unknown =
      StartContainer(unreadable, {}, unused, &NoCreate);
  EXPECT_EQ(unknown.result,
            base::unexpected(std::string(kRunningPortsUnreadableError)));
  EXPECT_FALSE(unknown.already_running);
  EXPECT_FALSE(unknown.port_conflict.has_value());
  EXPECT_EQ(unreadable.calls().size(), 2u);
}

// As Tauri, and builds before the loopback default, published them:
// Magician's port on every interface, Magicutor's on loopback.
constexpr char kExposedDockerPorts[] =
    R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"3002"},)"
    R"({"HostIp":"::","HostPort":"3002"}],)"
    R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})";

// C1, 2 Dec 20:50 (self c1-1530 r2 m2): the record says which bindings
// other machines reach, and which loopback publishes it serves only on
// every interface.
TEST(MagicanContainerRuntime, PublishedPortsRecordSaysWhatIsExposed) {
  const std::array<ContainerPublish, 2> ours =
      ContainerPublishes(3002, 3003, /*expose_lan=*/false);
  const PublishedPortsRecord loopback =
      ParsePublishedPortsRecord(ContainerTool::kDocker, kOurDockerPorts, ours);
  EXPECT_EQ(loopback.state, PublishedPorts::kCovered);
  EXPECT_FALSE(loopback.exposed_on_network);
  EXPECT_TRUE(loopback.wildcard_only_ports.empty());

  const PublishedPortsRecord tauri = ParsePublishedPortsRecord(
      ContainerTool::kDocker, kExposedDockerPorts, ours);
  EXPECT_EQ(tauri.state, PublishedPorts::kCovered);
  EXPECT_TRUE(tauri.exposed_on_network);
  EXPECT_EQ(tauri.wildcard_only_ports, (std::vector<uint16_t>{3002}));

  const PublishedPortsRecord both = ParsePublishedPortsRecord(
      ContainerTool::kDocker,
      R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"0.0.0.0","HostPort":"3003"}]})",
      ours);
  EXPECT_TRUE(both.exposed_on_network);
  EXPECT_EQ(both.wildcard_only_ports, (std::vector<uint16_t>{3002, 3003}));

  // Self c1-2050 r1 I1: a missing or empty HostIp is an unknown address.
  // It still serves, but it is never probed and never exposed: the
  // runtime's forwarder may bind 127.0.0.1 itself.
  const PublishedPortsRecord unknown = ParsePublishedPortsRecord(
      ContainerTool::kDocker,
      R"({"3002/tcp":[{"HostIp":"","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostPort":"3003"}]})",
      ours);
  EXPECT_EQ(unknown.state, PublishedPorts::kCovered);
  EXPECT_FALSE(unknown.exposed_on_network);
  EXPECT_TRUE(unknown.wildcard_only_ports.empty());

  // Beside an explicit every-interface binding of the same port, the
  // unknown one still keeps it from the probe; the explicit one exposes.
  const PublishedPortsRecord mixed = ParsePublishedPortsRecord(
      ContainerTool::kDocker,
      R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"3002"},)"
      R"({"HostIp":"","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
      ours);
  EXPECT_TRUE(mixed.exposed_on_network);
  EXPECT_TRUE(mixed.wildcard_only_ports.empty());

  // A binding on 127.0.0.1 itself needs no probe; a LAN address is
  // exposed all the same.
  const PublishedPortsRecord lan = ParsePublishedPortsRecord(
      ContainerTool::kDocker,
      R"({"3002/tcp":[{"HostIp":"127.0.0.1","HostPort":"3002"},)"
      R"({"HostIp":"0.0.0.0","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"},)"
      R"({"HostIp":"192.168.1.20","HostPort":"3003"}]})",
      ours);
  EXPECT_EQ(lan.state, PublishedPorts::kCovered);
  EXPECT_TRUE(lan.exposed_on_network);
  EXPECT_TRUE(lan.wildcard_only_ports.empty());

  // [::1] is loopback, but the browser's 127.0.0.1 does not reach it.
  const PublishedPortsRecord v6 = ParsePublishedPortsRecord(
      ContainerTool::kDocker,
      R"({"3002/tcp":[{"HostIp":"::1","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
      ours);
  EXPECT_EQ(v6.state, PublishedPorts::kNotCovered);
  EXPECT_FALSE(v6.exposed_on_network);
  EXPECT_TRUE(v6.wildcard_only_ports.empty());

  // Apple: a missing hostAddress is an unknown address (self c1-2050 r1
  // I1), not every interface: not probed, not exposed.
  const PublishedPortsRecord apple = ParsePublishedPortsRecord(
      ContainerTool::kAppleContainer,
      R"({"configuration":{"publishedPorts":[)"
      R"({"hostPort":3002,"containerPort":3002},)"
      R"({"hostAddress":"127.0.0.1","hostPort":3003,"containerPort":3003}]}})",
      ours);
  EXPECT_EQ(apple.state, PublishedPorts::kCovered);
  EXPECT_FALSE(apple.exposed_on_network);
  EXPECT_TRUE(apple.wildcard_only_ports.empty());

  // An explicit 0.0.0.0 is every interface on Apple too.
  const PublishedPortsRecord apple_exposed = ParsePublishedPortsRecord(
      ContainerTool::kAppleContainer,
      R"({"configuration":{"publishedPorts":[)"
      R"({"hostAddress":"0.0.0.0","hostPort":3002,"containerPort":3002},)"
      R"({"hostAddress":"127.0.0.1","hostPort":3003,"containerPort":3003}]}})",
      ours);
  EXPECT_TRUE(apple_exposed.exposed_on_network);
  EXPECT_EQ(apple_exposed.wildcard_only_ports, (std::vector<uint16_t>{3002}));

  const PublishedPortsRecord unreadable =
      ParsePublishedPortsRecord(ContainerTool::kDocker, "not json", ours);
  EXPECT_EQ(unreadable.state, PublishedPorts::kUnreadable);
  EXPECT_FALSE(unreadable.exposed_on_network);
  EXPECT_TRUE(unreadable.wildcard_only_ports.empty());
}

// C1, 2 Dec 20:50: an older container on every interface is running and
// exposed when nothing else holds 127.0.0.1 on its port. Only that port is
// probed; the one bound on 127.0.0.1 itself is not.
TEST(MagicanContainerRuntime, StartRunningOnEveryInterfaceIsRunningExposed) {
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  FakePorts ports({}, {});
  const ContainerStartResult start = StartContainer(cli, {}, ports, &NoCreate);
  EXPECT_TRUE(start.result.has_value());
  EXPECT_TRUE(start.already_running);
  EXPECT_TRUE(start.exposed_on_network);
  EXPECT_FALSE(start.port_conflict.has_value());
  EXPECT_EQ(ports.loopback_probed, (std::vector<uint16_t>{3002}));
  EXPECT_EQ(ports.checks, 0);
  EXPECT_EQ(ports.probes, 0);

  // A loopback record is not exposed and needs no probe.
  FakeCli loopback(ContainerTool::kDocker,
                   {Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)});
  FakePorts unprobed({}, {});
  const ContainerStartResult ours =
      StartContainer(loopback, {}, unprobed, &NoCreate);
  EXPECT_TRUE(ours.already_running);
  EXPECT_FALSE(ours.exposed_on_network);
  EXPECT_TRUE(unprobed.loopback_probed.empty());
}

// Self c1-1530 r2 m2, c1-2050 r1 I1: a socket bound to exactly
// 127.0.0.1:<port> beside an every-interface record takes the browser's
// traffic. It may be another app or our runtime's own forwarder (Lima), so
// the refusal is its own fixed text, which names no app and points at
// Recreate on this Mac only (loopback). Nothing is offered for freeing:
// our forwarder holds the same port.
TEST(MagicanContainerRuntime, LoopbackTakenBesideAnExposedRecordIsRefused) {
  constexpr char kTaken[] =
      "Port 3002 on this Mac is taken while the container is exposed on your "
      "network. Use Recreate on this Mac only (loopback) to fix it.";
  EXPECT_EQ(LoopbackTakenWhileExposedError(3002), kTaken);
  PortHolder forwarder(10);
  forwarder.executable = base::FilePath(kDockerBackend);
  forwarder.app_name = "Docker";
  PortHolder other(11);
  other.executable = base::FilePath("/Applications/Other.app/Contents/MacOS/o");
  other.app_name = "Other";
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  FakePorts ports({PortConflict(3002, {forwarder, other})}, {});
  ports.loopback_held = {3002};
  const ContainerStartResult start = StartContainer(cli, {}, ports, &NoCreate);
  EXPECT_EQ(start.result, base::unexpected(std::string(kTaken)));
  EXPECT_FALSE(start.already_running);
  EXPECT_FALSE(start.port_conflict.has_value());
  // lsof runs for the local log only.
  EXPECT_EQ(ports.checks, 1);
  EXPECT_EQ(ports.checked_ports, (std::vector<uint16_t>{3002}));
  EXPECT_TRUE(ports.freed_ports.empty());
  EXPECT_EQ(cli.calls().size(), 2u);

  // Held by a forwarder lsof names (limactl), or by nobody it names: the
  // same text.
  for (const PortConflicts& held : {
           PortConflicts{HeldBy(3002, 12, "/opt/homebrew/bin/limactl")},
           PortConflicts{},
       }) {
    FakeCli same_cli(ContainerTool::kDocker, {Exited(0, "running|img|x"),
                                              Exited(0, kExposedDockerPorts)});
    FakePorts same(held, {});
    same.loopback_held = {3002};
    const ContainerStartResult refused =
        StartContainer(same_cli, {}, same, &NoCreate);
    EXPECT_EQ(refused.result, base::unexpected(std::string(kTaken)));
    EXPECT_FALSE(refused.port_conflict.has_value());
    EXPECT_TRUE(same.freed_ports.empty());
  }

  // The pre-flight's path to a container running by now is the same.
  FakeCli preflight_cli(
      ContainerTool::kDocker,
      {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  FakePorts preflight({PortConflict(3002, {forwarder, other})}, {});
  preflight.loopback_held = {3002};
  const ContainerStartResult held =
      PreflightPorts(preflight_cli, {}, preflight);
  EXPECT_EQ(held.result, base::unexpected(std::string(kTaken)));
  EXPECT_FALSE(held.already_running);
  EXPECT_FALSE(held.port_conflict.has_value());
  EXPECT_TRUE(preflight.freed_ports.empty());

  // After Recreate on this Mac only (loopback) the record names 127.0.0.1
  // itself: no probe runs, whoever holds the port.
  FakeCli recreated_cli(ContainerTool::kDocker, {Exited(0, "running|img|x"),
                                                 Exited(0, kOurDockerPorts)});
  FakePorts recreated({}, {});
  recreated.loopback_held = {3002, 3003};
  const ContainerStartResult ours =
      StartContainer(recreated_cli, {}, recreated, &NoCreate);
  EXPECT_TRUE(ours.result.has_value());
  EXPECT_TRUE(ours.already_running);
  EXPECT_TRUE(recreated.loopback_probed.empty());
}

// Self c1-2050 r1 m1: get_status runs the start's 127.0.0.1 probe for a
// running exposed record, in process, and says when the port is taken.
// Docker reads the record with its own template; Apple container's comes
// from the one inspect (n2).
TEST(MagicanContainerRuntime, GetStatusProbesLoopbackBesideAnExposedRecord) {
  RuntimeConfig config;
  FakeCli docker(ContainerTool::kDocker,
                 {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  FakePorts free_ports({}, {});
  const ManagedContainerStatus exposed =
      ReadManagedContainerStatus(docker, config, free_ports);
  EXPECT_EQ(exposed.status, ContainerStatus::kRunning);
  EXPECT_TRUE(exposed.exposed_on_network);
  EXPECT_FALSE(exposed.loopback_taken);
  EXPECT_EQ(free_ports.loopback_probed, (std::vector<uint16_t>{3002}));
  ASSERT_EQ(docker.calls().size(), 2u);
  EXPECT_EQ(docker.calls()[0], InspectArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(docker.calls()[1],
            PublishedPortsArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(free_ports.checks, 0);

  FakeCli held_cli(ContainerTool::kDocker, {Exited(0, "running|img|x"),
                                            Exited(0, kExposedDockerPorts)});
  FakePorts held({}, {});
  held.loopback_held = {3002};
  const ManagedContainerStatus taken =
      ReadManagedContainerStatus(held_cli, config, held);
  EXPECT_TRUE(taken.exposed_on_network);
  EXPECT_TRUE(taken.loopback_taken);
  EXPECT_EQ(held.checks, 0);

  // A loopback record, a stopped container or an inspect that fails: no
  // probe, and nothing exposed.
  FakeCli loopback(ContainerTool::kDocker,
                   {Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)});
  FakePorts unprobed({}, {});
  unprobed.loopback_held = {3002, 3003};
  const ManagedContainerStatus ours =
      ReadManagedContainerStatus(loopback, config, unprobed);
  EXPECT_EQ(ours.status, ContainerStatus::kRunning);
  EXPECT_FALSE(ours.exposed_on_network);
  EXPECT_FALSE(ours.loopback_taken);
  EXPECT_TRUE(unprobed.loopback_probed.empty());
  ToolResult unlaunched;
  for (const ToolResult& answer :
       {Exited(0, "exited|img|x"), Exited(1), unlaunched}) {
    FakeCli cli(ContainerTool::kDocker, {answer});
    FakePorts ports({}, {});
    ports.loopback_held = {3002, 3003};
    const ManagedContainerStatus other =
        ReadManagedContainerStatus(cli, config, ports);
    EXPECT_NE(other.status, ContainerStatus::kRunning);
    EXPECT_FALSE(other.exposed_on_network);
    EXPECT_FALSE(other.loopback_taken);
    EXPECT_EQ(cli.calls().size(), 1u);
    EXPECT_TRUE(ports.loopback_probed.empty());
  }

  // Apple container: one inspect gives both the state and the record.
  FakeCli apple(
      ContainerTool::kAppleContainer,
      {Exited(0, R"([{"status":"running","configuration":{"publishedPorts":[)"
                 R"({"hostAddress":"0.0.0.0","hostPort":3002,)"
                 R"("containerPort":3002},)"
                 R"({"hostAddress":"127.0.0.1","hostPort":3003,)"
                 R"("containerPort":3003}]}}])")});
  FakePorts apple_ports({}, {});
  apple_ports.loopback_held = {3002};
  const ManagedContainerStatus apple_read =
      ReadManagedContainerStatus(apple, config, apple_ports);
  EXPECT_EQ(apple_read.status, ContainerStatus::kRunning);
  EXPECT_TRUE(apple_read.exposed_on_network);
  EXPECT_TRUE(apple_read.loopback_taken);
  ASSERT_EQ(apple.calls().size(), 1u);
  EXPECT_EQ(apple.calls()[0],
            InspectArgs(ContainerTool::kAppleContainer, "magician"));
  EXPECT_EQ(InspectArgs(ContainerTool::kAppleContainer, "magician"),
            PublishedPortsArgs(ContainerTool::kAppleContainer, "magician"));
  EXPECT_EQ(apple_ports.loopback_probed, (std::vector<uint16_t>{3002}));
}

// P4-setup-split (C2 review C-1): with network.expose_lan, Magician's port
// on every interface is what magician.toml asks for. It is lan_shared, not
// exposed_on_network, so the page never offers Recreate on this Mac only
// (loopback) for it. Anything beyond it is still exposed.
TEST(MagicanContainerRuntime, PublishedPortsRecordTellsTheLanOptInApart) {
  const std::array<ContainerPublish, 2> lan =
      ContainerPublishes(3002, 3003, /*expose_lan=*/true);
  // Docker's record of `-p 3002:3002 -p 127.0.0.1:3003:3003`.
  const PublishedPortsRecord shared = ParsePublishedPortsRecord(
      ContainerTool::kDocker, kExposedDockerPorts, lan);
  EXPECT_EQ(shared.state, PublishedPorts::kCovered);
  EXPECT_FALSE(shared.exposed_on_network);
  EXPECT_TRUE(shared.lan_shared);
  // A socket on exactly 127.0.0.1:3002 beside it would take the browser's
  // traffic, so the LAN publish is probed too (C2 review I-5).
  EXPECT_EQ(shared.wildcard_only_ports, (std::vector<uint16_t>{3002}));

  // The same record without the opt-in is a legacy exposed container.
  const PublishedPortsRecord legacy = ParsePublishedPortsRecord(
      ContainerTool::kDocker, kExposedDockerPorts,
      ContainerPublishes(3002, 3003, /*expose_lan=*/false));
  EXPECT_TRUE(legacy.exposed_on_network);
  EXPECT_FALSE(legacy.lan_shared);

  // Magicutor on every interface is never asked for.
  const PublishedPortsRecord magicutor = ParsePublishedPortsRecord(
      ContainerTool::kDocker,
      R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"0.0.0.0","HostPort":"3003"}]})",
      lan);
  EXPECT_EQ(magicutor.state, PublishedPorts::kCovered);
  EXPECT_TRUE(magicutor.exposed_on_network);
  EXPECT_TRUE(magicutor.lan_shared);
  EXPECT_EQ(magicutor.wildcard_only_ports, (std::vector<uint16_t>{3002, 3003}));

  // Nor is a specific LAN address: the browser publishes without one.
  const PublishedPortsRecord address = ParsePublishedPortsRecord(
      ContainerTool::kDocker,
      R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"3002"},)"
      R"({"HostIp":"192.168.1.20","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
      lan);
  EXPECT_TRUE(address.exposed_on_network);
  EXPECT_TRUE(address.lan_shared);

  // The opt-in saved, but the container still on loopback: not covered,
  // and neither shared nor exposed.
  const PublishedPortsRecord pending =
      ParsePublishedPortsRecord(ContainerTool::kDocker, kOurDockerPorts, lan);
  EXPECT_EQ(pending.state, PublishedPorts::kNotCovered);
  EXPECT_FALSE(pending.exposed_on_network);
  EXPECT_FALSE(pending.lan_shared);

  // An unknown address serves the LAN publish but is never "shared": where
  // its forwarder binds is not known.
  const PublishedPortsRecord unknown = ParsePublishedPortsRecord(
      ContainerTool::kDocker,
      R"({"3002/tcp":[{"HostIp":"","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})",
      lan);
  EXPECT_EQ(unknown.state, PublishedPorts::kCovered);
  EXPECT_FALSE(unknown.exposed_on_network);
  EXPECT_FALSE(unknown.lan_shared);
  EXPECT_TRUE(unknown.wildcard_only_ports.empty());

  // Apple container: an explicit 0.0.0.0 is the opt-in too.
  const PublishedPortsRecord apple = ParsePublishedPortsRecord(
      ContainerTool::kAppleContainer,
      R"({"configuration":{"publishedPorts":[)"
      R"({"hostAddress":"0.0.0.0","hostPort":3002,"containerPort":3002},)"
      R"({"hostAddress":"127.0.0.1","hostPort":3003,"containerPort":3003}]}})",
      lan);
  EXPECT_EQ(apple.state, PublishedPorts::kCovered);
  EXPECT_FALSE(apple.exposed_on_network);
  EXPECT_TRUE(apple.lan_shared);
}

// get_status says a shared container is shared, with its own texts, and
// still says "exposed" first when there is exposure beyond the opt-in.
TEST(MagicanContainerRuntime, ASharedRunningContainerSaysSo) {
  const RuntimeConfig config;
  const base::DictValue shared = ContainerStatusFor(
      ContainerTool::kDocker,
      {.status = ContainerStatus::kRunning, .lan_shared = true}, config);
  EXPECT_EQ(shared.FindBool("exposed_on_network"), false);
  EXPECT_EQ(shared.FindBool("lan_shared"), true);
  ASSERT_TRUE(shared.FindString("status_text"));
  EXPECT_EQ(*shared.FindString("status_text"),
            "running (shared on your network)");

  const base::DictValue taken =
      ContainerStatusFor(ContainerTool::kDocker,
                         {.status = ContainerStatus::kRunning,
                          .lan_shared = true,
                          .loopback_taken = true},
                         config);
  ASSERT_TRUE(taken.FindString("status_text"));
  EXPECT_EQ(*taken.FindString("status_text"),
            "running (shared on your network, and a port on this Mac is "
            "taken)");

  const base::DictValue both =
      ContainerStatusFor(ContainerTool::kDocker,
                         {.status = ContainerStatus::kRunning,
                          .exposed_on_network = true,
                          .lan_shared = true},
                         config);
  EXPECT_EQ(both.FindBool("exposed_on_network"), true);
  EXPECT_EQ(both.FindBool("lan_shared"), true);
  EXPECT_EQ(*both.FindString("status_text"),
            "running (exposed on your network)");

  const base::DictValue stopped = ContainerStatusFor(
      ContainerTool::kDocker,
      {.status = ContainerStatus::kStopped, .lan_shared = true}, config);
  EXPECT_EQ(stopped.FindBool("lan_shared"), false);
  EXPECT_TRUE(stopped.Find("status_text")->is_none());
}

TEST(MagicanContainerRuntime, PasswordLoginRequiresARecordedIpv4ApiPublish) {
  RuntimeConfig config;
  constexpr char kUnknownApiHost[] =
      R"({"3002/tcp":[{"HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})";
  FakeCli status(ContainerTool::kDocker, {Exited(0, kUnknownApiHost)});
  FakePorts ports({}, {});
  EXPECT_TRUE(
      CheckRunningContainerPorts(status, config, ports).already_running);
  FakeCli unknown(ContainerTool::kDocker, {Exited(0, kUnknownApiHost)});
  EXPECT_FALSE(CheckRunningContainerPorts(unknown, config, ports,
                                          /*require_verified_ipv4_api=*/true)
                   .already_running);
  FakeCli loopback(ContainerTool::kDocker, {Exited(0, kOurDockerPorts)});
  EXPECT_TRUE(CheckRunningContainerPorts(loopback, config, ports,
                                         /*require_verified_ipv4_api=*/true)
                  .already_running);
  EXPECT_TRUE(ports.loopback_probed.empty());
  constexpr char kWildcardAndUnknownApiHost[] =
      R"({"3002/tcp":[{"HostPort":"3002"},{"HostIp":"0.0.0.0","HostPort":"3002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})";
  FakeCli wildcard(ContainerTool::kDocker,
                   {Exited(0, kWildcardAndUnknownApiHost)});
  ports.loopback_held = {3002};
  EXPECT_FALSE(CheckRunningContainerPorts(wildcard, config, ports,
                                          /*require_verified_ipv4_api=*/true)
                   .already_running);
  EXPECT_EQ(ports.loopback_probed, (std::vector<uint16_t>{3002}));
}

// With the opt-in, a running shared container is already running and not
// exposed. A socket on exactly 127.0.0.1 beside it is refused with a text
// that offers no recreate (C2 review I-5).
TEST(MagicanContainerRuntime, StartRunningSharedContainer) {
  RuntimeConfig config;
  config.expose_lan = true;
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  FakePorts ports({}, {});
  const ContainerStartResult start =
      StartContainer(cli, config, ports, &NoCreate);
  EXPECT_TRUE(start.result.has_value());
  EXPECT_TRUE(start.already_running);
  EXPECT_FALSE(start.exposed_on_network);
  EXPECT_EQ(ports.loopback_probed, (std::vector<uint16_t>{3002}));

  constexpr char kShared[] =
      "Port 3002 on this Mac is taken by another app while Magican is "
      "shared on your network.";
  EXPECT_EQ(LoopbackTakenWhileSharedError(3002), kShared);
  FakeCli held_cli(ContainerTool::kDocker, {Exited(0, "running|img|x"),
                                            Exited(0, kExposedDockerPorts)});
  FakePorts held({}, {});
  held.loopback_held = {3002};
  const ContainerStartResult refused =
      StartContainer(held_cli, config, held, &NoCreate);
  EXPECT_EQ(refused.result, base::unexpected(std::string(kShared)));
  EXPECT_FALSE(refused.port_conflict.has_value());
  EXPECT_TRUE(held.freed_ports.empty());

  // get_status reads the same.
  FakeCli status_cli(ContainerTool::kDocker, {Exited(0, "running|img|x"),
                                              Exited(0, kExposedDockerPorts)});
  FakePorts status_ports({}, {});
  status_ports.loopback_held = {3002};
  const ManagedContainerStatus status =
      ReadManagedContainerStatus(status_cli, config, status_ports);
  EXPECT_FALSE(status.exposed_on_network);
  EXPECT_TRUE(status.lan_shared);
  EXPECT_TRUE(status.loopback_taken);
}

// The opt-in saved while the container still runs on loopback has its own
// text (C2 review C-1, item 6); other ports keep theirs.
TEST(MagicanContainerRuntime, StartRunningNotYetSharedSaysWhatToDo) {
  RuntimeConfig config;
  config.expose_lan = true;
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0, kOurDockerPorts),
               Exited(0, kOurDockerPorts)});
  FakePorts ports({}, {});
  const ContainerStartResult start =
      StartContainer(cli, config, ports, &NoCreate);
  EXPECT_EQ(start.result,
            base::unexpected(std::string(kRunningNotSharedYetError)));
  EXPECT_FALSE(start.already_running);
  EXPECT_EQ(cli.calls().size(), 3u);

  constexpr char kOtherPorts[] =
      R"({"3002/tcp":[{"HostIp":"127.0.0.1","HostPort":"4002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})";
  FakeCli other(ContainerTool::kDocker,
                {Exited(0, "running|img|x"), Exited(0, kOtherPorts),
                 Exited(0, kOtherPorts)});
  FakePorts other_ports({}, {});
  EXPECT_EQ(StartContainer(other, config, other_ports, &NoCreate).result,
            base::unexpected(std::string(kRunningWithOtherPortsError)));

  // Without the opt-in a loopback record is simply ours; no second read.
  FakeCli plain(ContainerTool::kDocker,
                {Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)});
  FakePorts plain_ports({}, {});
  EXPECT_TRUE(StartContainer(plain, RuntimeConfig(), plain_ports, &NoCreate)
                  .already_running);
  EXPECT_EQ(plain.calls().size(), 2u);
}

// recreate_loopback is for legacy exposure only: a container shared only
// as the opt-in asks is refused, so the button never undoes it (C2 review
// C-1, item 5).
TEST(MagicanContainerRuntime, RecreateLoopbackRefusesTheLanOptIn) {
  RuntimeConfig config;
  config.expose_lan = true;
  FakeCli shared(ContainerTool::kDocker,
                 {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  EXPECT_EQ(RecreateLoopbackRefusal(shared, config, /*config_loads=*/true),
            std::string(kRecreateLoopbackNotExposedError));
  // Without it, the same record is a legacy container the recreate fixes.
  FakeCli legacy(ContainerTool::kDocker,
                 {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  EXPECT_EQ(RecreateLoopbackRefusal(legacy, RuntimeConfig(),
                                    /*config_loads=*/true),
            std::nullopt);
}

// C1, 3 Dec 00:05: the 127.0.0.1 probe that cannot tell (EACCES below
// 1024, say) fails closed. A running exposed container is not answered
// running: the start, setup's running branch and the pre-flight's path to
// a container running by now refuse with the fixed text. No lsof runs, and
// nothing is offered for freeing.
TEST(MagicanContainerRuntime, ALoopbackProbeThatCannotTellRefusesTheStart) {
  constexpr char kCantCheck[] = "Can't check port 3002";
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  FakePorts ports({}, {});
  ports.loopback_unknown = {3002};
  const ContainerStartResult start = StartContainer(cli, {}, ports, &NoCreate);
  EXPECT_EQ(start.result, base::unexpected(std::string(kCantCheck)));
  EXPECT_FALSE(start.already_running);
  EXPECT_FALSE(start.port_conflict.has_value());
  EXPECT_EQ(ports.loopback_probed, (std::vector<uint16_t>{3002}));
  EXPECT_EQ(ports.checks, 0);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_EQ(cli.calls().size(), 2u);

  // One port taken on 127.0.0.1 and the other unknown: the unknown one
  // wins, so the refusal is the fixed text, never the taken one, and lsof
  // never runs.
  FakeCli both_cli(
      ContainerTool::kDocker,
      {Exited(0, "running|img|x"),
       Exited(0, R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"3002"}],)"
                 R"("3003/tcp":[{"HostIp":"0.0.0.0","HostPort":"3003"}]})")});
  FakePorts both({}, {});
  both.loopback_held = {3002};
  both.loopback_unknown = {3003};
  const ContainerStartResult refused =
      StartContainer(both_cli, {}, both, &NoCreate);
  EXPECT_EQ(refused.result,
            base::unexpected(std::string("Can't check port 3003")));
  EXPECT_FALSE(refused.port_conflict.has_value());
  EXPECT_EQ(both.loopback_probed, (std::vector<uint16_t>{3002, 3003}));
  EXPECT_EQ(both.checks, 0);

  // The pre-flight's path to a container running by now is the same.
  FakeCli preflight_cli(
      ContainerTool::kDocker,
      {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  FakePorts preflight({HeldBy(3002, 10, kDockerBackend, "Docker")}, {});
  preflight.loopback_unknown = {3002};
  const ContainerStartResult held =
      PreflightPorts(preflight_cli, {}, preflight);
  EXPECT_EQ(held.result, base::unexpected(std::string(kCantCheck)));
  EXPECT_FALSE(held.already_running);
  EXPECT_FALSE(held.port_conflict.has_value());
  EXPECT_EQ(preflight.checks, 0);
  EXPECT_TRUE(preflight.freed_ports.empty());

  // A record that binds 127.0.0.1 itself is not probed, so nothing is
  // unknown: already running.
  FakeCli loopback(ContainerTool::kDocker,
                   {Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)});
  FakePorts unprobed({}, {});
  unprobed.loopback_unknown = {3002, 3003};
  const ContainerStartResult ours =
      StartContainer(loopback, {}, unprobed, &NoCreate);
  EXPECT_TRUE(ours.result.has_value());
  EXPECT_TRUE(ours.already_running);
  EXPECT_TRUE(unprobed.loopback_probed.empty());
}

// C1, 3 Dec 00:05: get_status only reports. A 127.0.0.1 probe that cannot
// tell is not "taken": status_text stays the plain exposed text, and the
// start's own probe refuses the port.
TEST(MagicanContainerRuntime, GetStatusReadsAProbeThatCannotTellAsNotTaken) {
  RuntimeConfig config;
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  FakePorts ports({}, {});
  ports.loopback_unknown = {3002};
  const ManagedContainerStatus read =
      ReadManagedContainerStatus(cli, config, ports);
  EXPECT_EQ(read.status, ContainerStatus::kRunning);
  EXPECT_TRUE(read.exposed_on_network);
  EXPECT_FALSE(read.loopback_taken);
  EXPECT_EQ(ports.loopback_probed, (std::vector<uint16_t>{3002}));
  EXPECT_EQ(ports.checks, 0);
  const base::DictValue status =
      ContainerStatusFor(ContainerTool::kDocker, read, config);
  EXPECT_EQ(status.FindBool("exposed_on_network"), true);
  ASSERT_TRUE(status.FindString("status_text"));
  EXPECT_EQ(*status.FindString("status_text"), kRunningExposedStatusText);
}

// C1, 3 Dec 00:05: a host port the pre-flight cannot check (EACCES below
// 1024, say) fails closed. The start of a stopped or missing container is
// refused at once with the fixed text: no second inspect, no lsof, no
// `start` or create, and nothing offered for freeing, even beside a port
// another app holds.
TEST(MagicanContainerRuntime, APortThePreflightCannotCheckRefusesTheStart) {
  constexpr char kCantCheck[] = "Can't check port 3002";
  {
    FakeCli cli(ContainerTool::kDocker, {Exited(0, "exited|img|x")});
    FakePorts ports({HeldBy(3003, 11)}, {});
    ports.first_unknown = 3002;
    const ContainerStartResult start =
        StartContainer(cli, {}, ports, &NoCreate);
    EXPECT_EQ(start.result, base::unexpected(std::string(kCantCheck)));
    EXPECT_FALSE(start.already_running);
    EXPECT_FALSE(start.port_conflict.has_value());
    ASSERT_EQ(cli.calls().size(), 1u);
    EXPECT_EQ(cli.calls()[0].front(), "inspect");
    EXPECT_EQ(ports.probes, 1);
    EXPECT_EQ(ports.checks, 0);
    EXPECT_TRUE(ports.freed_ports.empty());
  }
  {
    FakeCli cli(ContainerTool::kDocker, {Exited(1)});
    FakePorts ports({}, {});
    ports.first_unknown = 3002;
    int creates = 0;
    const ContainerStartResult start =
        StartContainer(cli, {}, ports, [&creates]() -> ContainerResult {
          ++creates;
          return base::ok();
        });
    EXPECT_EQ(start.result, base::unexpected(std::string(kCantCheck)));
    EXPECT_FALSE(start.port_conflict.has_value());
    EXPECT_EQ(creates, 0);
    EXPECT_EQ(cli.calls().size(), 1u);
    EXPECT_EQ(ports.checks, 0);
  }
  {
    // The pre-flight alone: nothing is spawned.
    FakeCli cli(ContainerTool::kDocker, {});
    FakePorts ports({}, {});
    ports.first_unknown = 3002;
    const ContainerStartResult start = PreflightPorts(cli, {}, ports);
    EXPECT_EQ(start.result, base::unexpected(std::string(kCantCheck)));
    EXPECT_FALSE(start.already_running);
    EXPECT_FALSE(start.port_conflict.has_value());
    EXPECT_TRUE(cli.calls().empty());
    EXPECT_EQ(ports.checks, 0);
  }
  {
    // A restart whose port fails after the check before the stop: the
    // pre-flight after the stop refuses, and no `start` runs.
    FakeCli cli(ContainerTool::kDocker,
                {Exited(0, "running|img|x"), Exited(0)});
    FakePorts ports({}, {});
    ports.preflight_unknown = 3002;
    EXPECT_EQ(RestartContainer(cli, RuntimeConfig(), ports),
              base::unexpected(std::string(kCantCheck)));
    ASSERT_EQ(cli.calls().size(), 2u);
    EXPECT_EQ(cli.calls()[1], (Args{"stop", "magician"}));
    EXPECT_EQ(ports.unknown_probes, 1);
    EXPECT_EQ(ports.probes, 1);
    EXPECT_EQ(ports.checks, 0);
  }
}

// C2 swap r1 I-2: a missing container is never created shared on the
// network outside setup's LAN gate, whatever magician.toml still says.
TEST(MagicanContainerRuntime, StartNeverCreatesAMissingSharedContainer) {
  RuntimeConfig config;
  config.expose_lan = true;
  FakeCli cli(ContainerTool::kDocker, {Exited(1, "", "No such object")});
  FakePorts ports({}, {});
  bool created = false;
  const ContainerStartResult start =
      StartContainer(cli, config, ports, [&created]() -> ContainerResult {
        created = true;
        return base::ok();
      });
  EXPECT_EQ(start.result,
            base::unexpected(std::string(kSharedContainerMissingError)));
  EXPECT_FALSE(created);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_EQ(cli.calls().size(), 1u);
}

// C2 re-check N-5 and Opus r2's minor: before an owner read carries the
// stored session to 127.0.0.1, a wildcard-only Magician port must probe
// free there, and the probe is never skipped for a record that cannot be
// read or covers neither form. Asked by Run setup, whose record refusals
// keep the restart advice (C1, 3 Dec 11:05).
TEST(MagicanContainerRuntime, OwnerReadGoesOnlyToOurOwnLoopback) {
  constexpr OwnerReadSite kRun = OwnerReadSite::kRunSetup;
  RuntimeConfig shared;
  shared.expose_lan = true;
  // Shared as asked, 127.0.0.1 free: the read may go.
  FakeCli free_cli(ContainerTool::kDocker, {Exited(0, kExposedDockerPorts)});
  FakePorts free_ports({}, {});
  EXPECT_EQ(OwnerReadLoopbackRefusal(free_cli, shared, free_ports, kRun),
            std::nullopt);
  EXPECT_EQ(free_ports.loopback_probed, (std::vector<uint16_t>{3002}));
  // Held, or the probe cannot tell: refused.
  FakeCli held_cli(ContainerTool::kDocker, {Exited(0, kExposedDockerPorts)});
  FakePorts held({}, {});
  held.loopback_held = {3002};
  EXPECT_EQ(OwnerReadLoopbackRefusal(held_cli, shared, held, kRun),
            LoopbackTakenWhileSharedError(3002));
  FakeCli unknown_cli(ContainerTool::kDocker, {Exited(0, kExposedDockerPorts)});
  FakePorts unknown({}, {});
  unknown.loopback_unknown = {3002};
  EXPECT_EQ(OwnerReadLoopbackRefusal(unknown_cli, shared, unknown, kRun),
            CantCheckPortError(3002));

  // A pending share (opt-in saved, record on loopback): read again against
  // the loopback form; our forwarder holds 127.0.0.1, so no probe.
  FakeCli pending_cli(ContainerTool::kDocker,
                      {Exited(0, kOurDockerPorts), Exited(0, kOurDockerPorts)});
  FakePorts pending({}, {});
  EXPECT_EQ(OwnerReadLoopbackRefusal(pending_cli, shared, pending, kRun),
            std::nullopt);
  EXPECT_EQ(pending_cli.calls().size(), 2u);
  EXPECT_TRUE(pending.loopback_probed.empty());

  // A legacy container on every interface with sharing asked: probed.
  FakeCli legacy_cli(ContainerTool::kDocker, {Exited(0, kExposedDockerPorts)});
  FakePorts legacy({}, {});
  legacy.loopback_held = {3002};
  EXPECT_EQ(OwnerReadLoopbackRefusal(legacy_cli, RuntimeConfig(), legacy, kRun),
            LoopbackTakenWhileSharedError(3002));

  // Unreadable, or other ports in both forms: refused, never skipped.
  FakeCli unreadable_cli(ContainerTool::kDocker, {Exited(1, "{}")});
  FakePorts unreadable({}, {});
  EXPECT_EQ(OwnerReadLoopbackRefusal(unreadable_cli, shared, unreadable, kRun),
            std::string(kRunningPortsUnreadableError));
  constexpr char kOtherPorts[] =
      R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"4002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})";
  FakeCli other_cli(ContainerTool::kDocker,
                    {Exited(0, kOtherPorts), Exited(0, kOtherPorts)});
  FakePorts other({}, {});
  EXPECT_EQ(OwnerReadLoopbackRefusal(other_cli, shared, other, kRun),
            std::string(kRunningWithOtherPortsError));
  EXPECT_TRUE(other.loopback_probed.empty());
}

// C2 swap r1 I-1 (C1, 3 Dec 07:30 and 11:05): at recreate_loopback and
// restart_with_new_config the refused action is the recreate itself, so a
// record that covers neither form, or cannot be read, names C1's way out
// instead of "restart with the new config". Run setup keeps its text. The
// site changes only the wording: each refuses, and never probes, alike.
TEST(MagicanContainerRuntime, OwnerReadRecordRefusalsAreNeverCircular) {
  constexpr std::string_view kWayOut =
      "Turn off sharing, recreate Magican, sign in, then share again.";
  EXPECT_TRUE(std::string_view(kSharedWithOtherPortsError).ends_with(kWayOut));
  EXPECT_TRUE(std::string_view(kSharedPortsUnreadableError).ends_with(kWayOut));
  EXPECT_TRUE(std::string_view(kRunningWithOtherPortsError)
                  .ends_with("Restart it with the new config to use them."));
  EXPECT_TRUE(std::string_view(kRunningPortsUnreadableError)
                  .ends_with("Restart it with the new config."));

  constexpr char kOtherPorts[] =
      R"({"3002/tcp":[{"HostIp":"0.0.0.0","HostPort":"4002"}],)"
      R"("3003/tcp":[{"HostIp":"127.0.0.1","HostPort":"3003"}]})";
  struct Case {
    OwnerReadSite site;
    std::string_view other_ports;
    std::string_view unreadable;
  };
  for (const Case& site_case : {
           Case{OwnerReadSite::kRunSetup, kRunningWithOtherPortsError,
                kRunningPortsUnreadableError},
           Case{OwnerReadSite::kRecreateLoopback, kSharedWithOtherPortsError,
                kSharedPortsUnreadableError},
           Case{OwnerReadSite::kRestartWithNewConfig,
                kSharedWithOtherPortsError, kSharedPortsUnreadableError},
           // The image update passes the recreate's gates with sharing on
           // (R1 design, section 4), so it answers the recreate's way out.
           Case{OwnerReadSite::kContainerUpdate, kSharedWithOtherPortsError,
                kSharedPortsUnreadableError},
       }) {
    SCOPED_TRACE(static_cast<int>(site_case.site));
    RuntimeConfig shared;
    shared.expose_lan = true;
    FakeCli other_cli(ContainerTool::kDocker,
                      {Exited(0, kOtherPorts), Exited(0, kOtherPorts)});
    FakePorts other({}, {});
    EXPECT_EQ(
        OwnerReadLoopbackRefusal(other_cli, shared, other, site_case.site),
        std::string(site_case.other_ports));
    EXPECT_EQ(other_cli.calls().size(), 2u);
    EXPECT_TRUE(other.loopback_probed.empty());

    FakeCli unreadable_cli(ContainerTool::kDocker, {Exited(1, "{}")});
    FakePorts unreadable({}, {});
    EXPECT_EQ(OwnerReadLoopbackRefusal(unreadable_cli, shared, unreadable,
                                       site_case.site),
              std::string(site_case.unreadable));
    EXPECT_TRUE(unreadable.loopback_probed.empty());

    // The loopback answers are the same at every site.
    FakeCli held_cli(ContainerTool::kDocker, {Exited(0, kExposedDockerPorts)});
    FakePorts held({}, {});
    held.loopback_held = {3002};
    EXPECT_EQ(OwnerReadLoopbackRefusal(held_cli, shared, held, site_case.site),
              LoopbackTakenWhileSharedError(3002));
    FakeCli free_cli(ContainerTool::kDocker, {Exited(0, kExposedDockerPorts)});
    FakePorts free_ports({}, {});
    EXPECT_EQ(
        OwnerReadLoopbackRefusal(free_cli, shared, free_ports, site_case.site),
        std::nullopt);
  }
}

TEST(MagicanContainerRuntime, StartStoppedStartsTheExistingContainer) {
  FakeCli cli(ContainerTool::kDocker, {Exited(0, "exited|img|x"), Exited(0)});
  FakePorts ports({}, {});
  EXPECT_TRUE(StartContainer(cli, {}, ports, &NoCreate).result.has_value());
  ASSERT_EQ(cli.calls().size(), 2u);
  EXPECT_EQ(cli.calls()[1], (Args{"start", "magician"}));
  // The in-process pre-flight on the configured host ports, no lsof. Each
  // is probed where `-p` publishes it (X3 r1 P1).
  EXPECT_EQ(ports.probes, 1);
  EXPECT_EQ(ports.probed_ports, (std::vector<uint16_t>{3002, 3003}));
  const std::array<ContainerPublish, 2> published =
      ContainerPublishes(RuntimeConfig());
  EXPECT_EQ(ports.probed_publishes,
            std::vector<ContainerPublish>(published.begin(), published.end()));
  EXPECT_EQ(ports.checks, 0);
}

// C1 12:25 (self x1r2 m2): a host port in use stops the start of a stopped
// container before the CLI runs, with the fixed text. The managed container
// is asked first (still stopped), then lsof.
TEST(MagicanContainerRuntime, StartStoppedWithAPortInUseRunsNoStart) {
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "exited|img|x"), Exited(0, "exited|img|x")});
  FakePorts ports({HeldBy(3003, 11)}, {});
  const ContainerStartResult start = StartContainer(cli, {}, ports, &NoCreate);
  EXPECT_EQ(start.result, base::unexpected(std::string(
                              "Port 3003 is already in use by another app")));
  ASSERT_TRUE(start.port_conflict.has_value());
  ASSERT_EQ(cli.calls().size(), 2u);
  EXPECT_EQ(cli.calls()[0].front(), "inspect");
  EXPECT_EQ(cli.calls()[1].front(), "inspect");
  EXPECT_EQ(ports.checks, 1);
  EXPECT_TRUE(ports.freed_ports.empty());
}

// The probe finds a port held and a fresh inspect finds the managed
// container running (started meanwhile) with the configured ports: already
// running, so no `start`, and no holder is looked at.
TEST(MagicanContainerRuntime, StartStoppedFindsOurContainerServing) {
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "exited|img|x"), Exited(0, "running|img|x"),
               Exited(0, kOurDockerPorts)});
  FakePorts ports({HeldBy(3002, 10, kDockerBackend, "Docker")}, {});
  const ContainerStartResult start = StartContainer(cli, {}, ports, &NoCreate);
  EXPECT_TRUE(start.result.has_value());
  EXPECT_TRUE(start.already_running);
  EXPECT_FALSE(start.port_conflict.has_value());
  ASSERT_EQ(cli.calls().size(), 3u);
  EXPECT_EQ(cli.calls()[1].front(), "inspect");
  EXPECT_EQ(cli.calls()[2],
            PublishedPortsArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(ports.checks, 0);
  EXPECT_TRUE(ports.freed_ports.empty());
}

// Self c1-1530 r1 I1, m1: while the managed container is not running, a
// forwarder never makes a port ours, and a port only forwarders hold is
// refused without being offered for freeing.
TEST(MagicanContainerRuntime, AForwarderIsNeverOursNorOffered) {
  {
    FakeCli cli(ContainerTool::kDocker,
                {Exited(0, "exited|img|x"), Exited(0, "exited|img|x")});
    FakePorts ports({HeldBy(3002, 10, kDockerBackend, "Docker")}, {});
    const ContainerStartResult start =
        StartContainer(cli, {}, ports, &NoCreate);
    EXPECT_EQ(start.result,
              base::unexpected(std::string("Port 3002 is in use by Docker")));
    EXPECT_FALSE(start.already_running);
    EXPECT_FALSE(start.port_conflict.has_value());
    EXPECT_EQ(cli.calls().size(), 2u);
    EXPECT_EQ(ports.checks, 1);
  }
  {
    // Missing, and still missing at the second inspect.
    FakeCli cli(ContainerTool::kDocker, {Exited(1), Exited(1)});
    FakePorts ports({HeldBy(3002, 10, kDockerBackend, "Docker")}, {});
    const ContainerStartResult start =
        StartContainer(cli, {}, ports, &NoCreate);
    EXPECT_FALSE(start.result.has_value());
    EXPECT_FALSE(start.port_conflict.has_value());
  }
  {
    // A forwarder beside another app: only the other app's port is
    // offered, and the text names it.
    FakeCli cli(ContainerTool::kDocker,
                {Exited(0, "exited|img|x"), Exited(0, "exited|img|x")});
    FakePorts ports(
        {HeldBy(3002, 10, kDockerBackend, "Docker"),
         HeldBy(3003, 11, "/Applications/Other.app/Contents/MacOS/o", "Other")},
        {});
    const ContainerStartResult start =
        StartContainer(cli, {}, ports, &NoCreate);
    EXPECT_EQ(start.result,
              base::unexpected(std::string("Port 3003 is in use by Other")));
    ASSERT_TRUE(start.port_conflict.has_value());
    ASSERT_EQ(start.port_conflict->size(), 1u);
    EXPECT_EQ(start.port_conflict->front().port, 3003);
  }
  {
    // lsof named nobody: unverified, refused, and offered (Free signals
    // nothing for it and answers it still blocked).
    FakeCli cli(ContainerTool::kDocker,
                {Exited(0, "exited|img|x"), Exited(0, "exited|img|x")});
    FakePorts ports({PortConflict(3002, {})}, {});
    const ContainerStartResult start =
        StartContainer(cli, {}, ports, &NoCreate);
    EXPECT_EQ(start.result, base::unexpected(std::string(
                                "Port 3002 is already in use by another app")));
    EXPECT_TRUE(start.port_conflict.has_value());
    EXPECT_EQ(cli.calls().size(), 2u);
  }
}

TEST(MagicanContainerRuntime, StartRestartingIsRefused) {
  FakeCli cli(ContainerTool::kDocker, {Exited(0, "restarting|img|x")});
  FakePorts ports({}, {});
  EXPECT_EQ(StartContainer(cli, {}, ports, &NoCreate).result,
            base::unexpected(std::string("Container is already restarting")));
}

// P2-02 slice 4b: a missing container is created after the pre-flight.
TEST(MagicanContainerRuntime, StartMissingRunsThePreflightThenCreates) {
  FakeCli cli(ContainerTool::kDocker, {Exited(1)});
  FakePorts ports({}, {});
  int creates = 0;
  const ContainerStartResult start =
      StartContainer(cli, {}, ports, [&creates]() -> ContainerResult {
        ++creates;
        return base::ok();
      });
  EXPECT_TRUE(start.result.has_value());
  EXPECT_FALSE(start.port_conflict.has_value());
  EXPECT_EQ(ports.probes, 1);
  EXPECT_EQ(creates, 1);
  ASSERT_EQ(cli.calls().size(), 1u);
  EXPECT_EQ(cli.calls()[0].front(), "inspect");
}

TEST(MagicanContainerRuntime, StartMissingWithAForeignHolderCreatesNothing) {
  FakeCli cli(ContainerTool::kDocker, {Exited(1), Exited(1)});
  FakePorts ports({HeldBy(3003, 11)}, {});
  const ContainerStartResult start = StartContainer(cli, {}, ports, &NoCreate);
  EXPECT_EQ(start.result, base::unexpected(std::string(
                              "Port 3003 is already in use by another app")));
  ASSERT_TRUE(start.port_conflict.has_value());
  EXPECT_TRUE(ports.freed_ports.empty());
}

TEST(MagicanContainerRuntime, StartMissingAnswersTheCreatesError) {
  FakeCli cli(ContainerTool::kDocker, {Exited(1)});
  FakePorts ports({}, {});
  const ContainerStartResult start =
      StartContainer(cli, {}, ports, []() -> ContainerResult {
        return base::unexpected(std::string("create failed"));
      });
  EXPECT_EQ(start.result, base::unexpected(std::string("create failed")));
  EXPECT_FALSE(start.port_conflict.has_value());
}

// X3 r3 I6: a holder that only looks like the app's own (a runtime's
// forwarder, which serves other containers too) is never freed by the
// pre-flight; the create is refused, with the holder's app name.
TEST(MagicanContainerRuntime, PreflightFreesNoHolder) {
  FakePorts ports({HeldBy(4002, 10, kDockerBackend, "Docker")}, {});
  RuntimeConfig config;
  config.magician_port = 4002;
  // The forwarder is not ours: the managed container is missing.
  FakeCli cli(ContainerTool::kDocker, {Exited(1)});
  const ContainerStartResult start = PreflightPorts(cli, config, ports);
  EXPECT_EQ(ports.checked_ports, (std::vector<uint16_t>{4002, 3003}));
  EXPECT_TRUE(ports.freed_ports.empty());
  EXPECT_EQ(start.result,
            base::unexpected(std::string("Port 4002 is in use by Docker")));
  // Only a forwarder holds it: not offered for freeing (self c1-1530 r1
  // I1).
  EXPECT_FALSE(start.port_conflict.has_value());
}

TEST(MagicanContainerRuntime, PreflightNeverFreesForeignHolders) {
  FakePorts ports({HeldBy(3003, 11, "/Users/me/secret/bin/node")}, {});
  FakeCli cli(ContainerTool::kDocker, {Exited(1)});
  const ContainerStartResult start = PreflightPorts(cli, {}, ports);
  EXPECT_TRUE(ports.freed_ports.empty());
  // C1 15:30: the fixed text; no pid, command or path reaches the reply,
  // and the page's `port-conflict` holds the port without them.
  ASSERT_FALSE(start.result.has_value());
  EXPECT_EQ(start.result.error(), "Port 3003 is already in use by another app");
  EXPECT_EQ(start.result.error().find("node"), std::string::npos);
  EXPECT_EQ(start.result.error().find("11"), std::string::npos);
  ASSERT_TRUE(start.port_conflict.has_value());
  EXPECT_EQ(start.port_conflict->front().port, 3003);
}

// Free ports spawn nothing: the in-process probe answers, and lsof's check
// never runs.
TEST(MagicanContainerRuntime, PreflightWithClearPortsFreesNothing) {
  FakePorts ports({}, {});
  FakeCli cli(ContainerTool::kDocker, {});
  EXPECT_TRUE(PreflightPorts(cli, {}, ports).result.has_value());
  EXPECT_EQ(ports.probes, 1);
  EXPECT_EQ(ports.checks, 0);
  EXPECT_TRUE(ports.freed_ports.empty());
}

// A port the probe saw held but that the check finds free (released in
// between) is clear.
TEST(MagicanContainerRuntime, PreflightPassesAPortReleasedBeforeTheCheck) {
  FakePorts ports({}, {});
  ports.first_in_use = 3002;
  FakeCli cli(ContainerTool::kDocker, {Exited(1)});
  const ContainerStartResult start = PreflightPorts(cli, {}, ports);
  EXPECT_TRUE(start.result.has_value());
  EXPECT_FALSE(start.port_conflict.has_value());
  EXPECT_EQ(ports.checks, 1);
}

// Self c1-1530 r1 I1: free_ports asks the managed container right before
// anything is signalled. While it runs or restarts, or its state cannot be
// read, nothing is freed, whatever the page's last check holds.
TEST(MagicanContainerRuntime, FreePortsSignalsNothingWhileOurContainerRuns) {
  const PortConflicts last_check = {HeldBy(3002, 11),
                                    HeldBy(3003, 10, kDockerBackend, "Docker")};
  ToolResult unlaunched;
  for (const auto& [answer, error] :
       std::initializer_list<std::pair<ToolResult, const char*>>{
           {Exited(0, "running|img|x"), kFreePortsWhileRunningError},
           {Exited(0, "restarting|img|x"), kFreePortsWhileRunningError},
           {unlaunched, kFreePortsDockerNotAnsweringError},
       }) {
    FakeCli cli(ContainerTool::kDocker, {answer});
    FakePorts ports({}, {3003});
    EXPECT_EQ(
        FreePortsUnlessContainerRuns(ManagedFacts(), ContainerTool::kDocker,
                                     {&cli}, ports, last_check),
        base::unexpected(std::string(error)));
    EXPECT_TRUE(ports.freed_ports.empty());
    ASSERT_EQ(cli.calls().size(), 1u);
    // Self c1-2050 r1 m2: a typed inspect, which only a container answers.
    EXPECT_EQ(cli.calls()[0], (Args{"container", "inspect", "--format",
                                    kDockerFormat, "magician"}));
  }
  // Exited, or confirmed missing: Free runs, with its own never-kill rules.
  for (const ToolResult& answer :
       {Exited(0, "exited|img|x"),
        Exited(1, "", "Error: No such container: magician")}) {
    FakeCli cli(ContainerTool::kDocker, {answer});
    FakePorts ports({}, {3003});
    EXPECT_EQ(
        FreePortsUnlessContainerRuns(ManagedFacts(), ContainerTool::kDocker,
                                     {&cli}, ports, last_check),
        std::vector<uint16_t>{3003});
    EXPECT_EQ(ports.freed_ports, (std::vector<uint16_t>{3002, 3003}));
  }
}

// X3 P2-02 r5: in the container placement, free_ports signals nothing
// when the managed container cannot be asked: no CLI, no name, or a
// magician.toml that did not load (its name would be the default's).
// These are RunCommand's own inputs: the facts it read, the detected tool
// and a CLI for each program ResolveGateProgram found.
TEST(MagicanContainerRuntime, FreePortsInTheContainerPlacementFailsClosed) {
  EXPECT_EQ(FreePortsNoCliError(ContainerTool::kDocker),
            "Nothing was freed: Magican can't find Docker, so it can't "
            "confirm its container is stopped. Quit the app holding the "
            "port.");
  EXPECT_EQ(FreePortsNoCliError(ContainerTool::kAppleContainer),
            "Nothing was freed: Magican can't find Apple Container, so it "
            "can't confirm its container is stopped. Quit the app holding "
            "the port.");
  const PortConflicts last_check = {HeldBy(3002, 11)};
  ASSERT_EQ(ManagedFacts().placement(), Placement::kContainer);
  for (ContainerTool tool :
       {ContainerTool::kDocker, ContainerTool::kAppleContainer}) {
    FakePorts ports({}, {});
    EXPECT_EQ(FreePortsUnlessContainerRuns(ManagedFacts(), tool, {}, ports,
                                           last_check),
              base::unexpected(std::string(FreePortsNoCliError(tool))));
    EXPECT_TRUE(ports.freed_ports.empty());
    // Only the other runtime's CLI: the detected runtime's container still
    // cannot be asked, so nothing runs.
    FakeCli other(tool == ContainerTool::kDocker
                      ? ContainerTool::kAppleContainer
                      : ContainerTool::kDocker,
                  {});
    EXPECT_EQ(FreePortsUnlessContainerRuns(ManagedFacts(), tool, {&other},
                                           ports, last_check),
              base::unexpected(std::string(FreePortsNoCliError(tool))));
    EXPECT_TRUE(other.calls().empty());
    EXPECT_TRUE(ports.freed_ports.empty());
  }
  struct Case {
    RuntimeFacts facts;
    bool has_cli;
    const char* error;
  };
  std::vector<Case> cases;
  cases.push_back({ManagedFacts(""), true, kFreePortsNoContainerNameError});
  cases.push_back({ManagedFacts(" \t"), true, kFreePortsNoContainerNameError});
  RuntimeFacts unreadable = ManagedFacts();
  unreadable.config_loads = false;
  cases.push_back({unreadable, true, kFreePortsConfigUnreadableError});
  cases.push_back({unreadable, false, kFreePortsConfigUnreadableError});
  for (const Case& c : cases) {
    FakeCli cli(ContainerTool::kDocker, {});
    FakePorts ports({}, {});
    std::vector<ContainerCli*> clis;
    if (c.has_cli) {
      clis.push_back(&cli);
    }
    EXPECT_EQ(FreePortsUnlessContainerRuns(c.facts, ContainerTool::kDocker,
                                           clis, ports, last_check),
              base::unexpected(std::string(c.error)));
    EXPECT_TRUE(cli.calls().empty());
    EXPECT_TRUE(ports.freed_ports.empty());
  }
}

// X3 P2-02 r5: the native and external placements free without an inspect
// only when no container CLI is installed, since only that CLI can have
// started a managed container. With a CLI, the gate asks about the
// configured name, which counts only when magician.toml loaded.
TEST(MagicanContainerRuntime, FreePortsOutsideTheContainerPlacement) {
  const PortConflicts last_check = {HeldBy(3002, 11)};
  for (Placement placement : {Placement::kNative, Placement::kExternal}) {
    ASSERT_EQ(UnmanagedFacts(placement).placement(), placement);
    // No CLI: Free runs, whatever magician.toml says.
    RuntimeFacts unreadable = UnmanagedFacts(placement);
    unreadable.config_loads = false;
    for (const RuntimeFacts& facts :
         {UnmanagedFacts(placement), UnmanagedFacts(placement, ""),
          unreadable}) {
      FakePorts ports({}, {});
      EXPECT_EQ(FreePortsUnlessContainerRuns(facts, ContainerTool::kDocker, {},
                                             ports, last_check),
                std::vector<uint16_t>{});
      EXPECT_EQ(ports.freed_ports, (std::vector<uint16_t>{3002}));
    }
    // A CLI: an unreadable magician.toml or an empty name refuses, before
    // any inspect.
    for (const auto& [facts, error] :
         std::initializer_list<std::pair<RuntimeFacts, const char*>>{
             {unreadable, kFreePortsConfigUnreadableError},
             {UnmanagedFacts(placement, ""), kFreePortsNoContainerNameError},
         }) {
      FakeCli cli(ContainerTool::kDocker, {});
      FakePorts ports({}, {});
      EXPECT_EQ(FreePortsUnlessContainerRuns(facts, ContainerTool::kDocker,
                                             {&cli}, ports, last_check),
                base::unexpected(std::string(error)));
      EXPECT_TRUE(cli.calls().empty());
      EXPECT_TRUE(ports.freed_ports.empty());
    }
    // A CLI and a loaded name: the gate decides.
    FakeCli running(ContainerTool::kDocker, {Exited(0, "running|img|x")});
    FakePorts held({}, {});
    EXPECT_EQ(FreePortsUnlessContainerRuns(UnmanagedFacts(placement),
                                           ContainerTool::kDocker, {&running},
                                           held, last_check),
              base::unexpected(std::string(kFreePortsWhileRunningError)));
    EXPECT_TRUE(held.freed_ports.empty());
    FakeCli exited(ContainerTool::kDocker, {Exited(0, "exited|img|x")});
    FakePorts freed({}, {});
    EXPECT_TRUE(FreePortsUnlessContainerRuns(UnmanagedFacts(placement),
                                             ContainerTool::kDocker, {&exited},
                                             freed, last_check)
                    .has_value());
    ASSERT_EQ(exited.calls().size(), 1u);
    EXPECT_EQ(exited.calls()[0], (Args{"container", "inspect", "--format",
                                       kDockerFormat, "magician"}));
    EXPECT_EQ(freed.freed_ports, (std::vector<uint16_t>{3002}));
  }
}

// C1, 3 Dec 03:30 (self x3fix-eacces r1 m5): free_ports asks every
// container CLI that resolves, not only the detected runtime's. A Docker
// CLI that only ~/.orbstack/bin holds, on a Mac whose detected runtime is
// Apple container, is asked as RunCommand would find it.
TEST(MagicanContainerRuntime, FreePortsAsksADockerCliInAUserFolder) {
  const PortConflicts last_check = {HeldBy(3002, 11)};
  const base::FilePath program = ResolveGateProgram(
      ContainerTool::kDocker, base::FilePath("/Users/someone"),
      std::string("/usr/bin:/bin"), [](const base::FilePath&) { return false; },
      [](const base::FilePath& path) {
        return path.value() == "/Users/someone/.orbstack/bin/docker";
      });
  ASSERT_EQ(program, base::FilePath("/Users/someone/.orbstack/bin/docker"));
  ASSERT_TRUE(ResolveGateProgram(
                  ContainerTool::kAppleContainer,
                  base::FilePath("/Users/someone"),
                  std::string("/usr/bin:/bin"),
                  [](const base::FilePath&) { return false; },
                  [](const base::FilePath&) { return false; })
                  .empty());
  for (Placement placement : {Placement::kNative, Placement::kExternal}) {
    FakeCli docker(ContainerTool::kDocker, {Exited(0, "running|img|x")});
    FakePorts ports({}, {});
    EXPECT_EQ(FreePortsUnlessContainerRuns(UnmanagedFacts(placement),
                                           ContainerTool::kAppleContainer,
                                           {&docker}, ports, last_check),
              base::unexpected(std::string(kFreePortsWhileRunningError)));
    ASSERT_EQ(docker.calls().size(), 1u);
    EXPECT_EQ(docker.calls()[0], (Args{"container", "inspect", "--format",
                                       kDockerFormat, "magician"}));
    EXPECT_TRUE(ports.freed_ports.empty());
  }
}

// C1, 3 Dec 03:30: with both CLIs installed, an older Docker container
// that still runs after an upgrade to macOS 26 refuses, whatever Apple
// container says. The detected runtime is asked first, and the first
// refusal ends the gate. Free runs only when both confirm.
TEST(MagicanContainerRuntime, FreePortsNeedsEveryCliToConfirm) {
  const PortConflicts last_check = {HeldBy(3002, 11)};
  const Args apple_inspect = {"inspect", "magician"};
  const Args docker_inspect = {"container", "inspect", "--format",
                               kDockerFormat, "magician"};
  const ToolResult apple_missing = Exited(0, "[]");
  const ToolResult docker_missing =
      Exited(1, "", "Error: No such container: magician");
  for (const RuntimeFacts& facts :
       {ManagedFacts(), UnmanagedFacts(Placement::kNative),
        UnmanagedFacts(Placement::kExternal)}) {
    // Apple container: missing. Docker: running.
    {
      FakeCli apple(ContainerTool::kAppleContainer, {apple_missing});
      FakeCli docker(ContainerTool::kDocker, {Exited(0, "running|img|x")});
      FakePorts ports({}, {});
      EXPECT_EQ(
          FreePortsUnlessContainerRuns(facts, ContainerTool::kAppleContainer,
                                       {&docker, &apple}, ports, last_check),
          base::unexpected(std::string(kFreePortsWhileRunningError)));
      EXPECT_EQ(apple.calls(), (std::vector<Args>{apple_inspect}));
      EXPECT_EQ(docker.calls(), (std::vector<Args>{docker_inspect}));
      EXPECT_TRUE(ports.freed_ports.empty());
    }
    // Docker does not answer: nothing confirms its container stopped.
    {
      FakeCli apple(ContainerTool::kAppleContainer, {apple_missing});
      FakeCli docker(ContainerTool::kDocker, {Exited(1)});
      FakePorts ports({}, {});
      EXPECT_EQ(
          FreePortsUnlessContainerRuns(facts, ContainerTool::kAppleContainer,
                                       {&apple, &docker}, ports, last_check),
          base::unexpected(std::string(kFreePortsDockerNotAnsweringError)));
      EXPECT_TRUE(ports.freed_ports.empty());
    }
    // The detected runtime refuses first; Docker is not asked.
    {
      FakeCli apple(ContainerTool::kAppleContainer,
                    {Exited(0, R"([{"status":"running"}])")});
      FakeCli docker(ContainerTool::kDocker, {});
      FakePorts ports({}, {});
      EXPECT_EQ(
          FreePortsUnlessContainerRuns(facts, ContainerTool::kAppleContainer,
                                       {&docker, &apple}, ports, last_check),
          base::unexpected(std::string(kFreePortsWhileRunningError)));
      EXPECT_EQ(apple.calls(), (std::vector<Args>{apple_inspect}));
      EXPECT_TRUE(docker.calls().empty());
      EXPECT_TRUE(ports.freed_ports.empty());
    }
    // Both say missing: Free runs, with its own never-kill rules.
    {
      FakeCli apple(ContainerTool::kAppleContainer, {apple_missing});
      FakeCli docker(ContainerTool::kDocker, {docker_missing});
      FakePorts ports({}, {});
      EXPECT_EQ(
          FreePortsUnlessContainerRuns(facts, ContainerTool::kAppleContainer,
                                       {&docker, &apple}, ports, last_check),
          std::vector<uint16_t>{});
      EXPECT_EQ(apple.calls(), (std::vector<Args>{apple_inspect}));
      EXPECT_EQ(docker.calls(), (std::vector<Args>{docker_inspect}));
      EXPECT_EQ(ports.freed_ports, (std::vector<uint16_t>{3002}));
    }
  }
  // magician.toml must load before either is asked.
  RuntimeFacts unreadable = UnmanagedFacts(Placement::kNative);
  unreadable.config_loads = false;
  FakeCli apple(ContainerTool::kAppleContainer, {});
  FakeCli docker(ContainerTool::kDocker, {});
  FakePorts ports({}, {});
  EXPECT_EQ(
      FreePortsUnlessContainerRuns(unreadable, ContainerTool::kAppleContainer,
                                   {&apple, &docker}, ports, last_check),
      base::unexpected(std::string(kFreePortsConfigUnreadableError)));
  EXPECT_TRUE(apple.calls().empty());
  EXPECT_TRUE(docker.calls().empty());
  EXPECT_TRUE(ports.freed_ports.empty());
}

// C1, 2 Dec 20:50 (self c1-1530 r2 m1): Free runs only on an explicit
// exited, created or dead state, or a confirmed not-found. A paused
// container (its forward still listens), a daemon that does not answer or
// a state nobody named signals nothing.
TEST(MagicanContainerRuntime,
     FreePortsSignalsOnlyForAStoppedOrMissingContainer) {
  const PortConflicts last_check = {HeldBy(3002, 11)};
  for (const auto& [answer, error] :
       std::initializer_list<std::pair<ToolResult, const char*>>{
           {Exited(0, "paused|img|x"), kFreePortsNotStoppedError},
           {Exited(0, "removing|img|x"), kFreePortsNotStoppedError},
           {Exited(1, "",
                   "Cannot connect to the Docker daemon at "
                   "unix:///var/run/docker.sock. Is the docker daemon "
                   "running?"),
            kFreePortsDockerNotAnsweringError},
           {Exited(1), kFreePortsDockerNotAnsweringError},
           {Exited(0, ""), kFreePortsDockerNotAnsweringError},
       }) {
    FakeCli cli(ContainerTool::kDocker, {answer});
    FakePorts ports({}, {});
    EXPECT_EQ(
        FreePortsUnlessContainerRuns(ManagedFacts(), ContainerTool::kDocker,
                                     {&cli}, ports, last_check),
        base::unexpected(std::string(error)));
    EXPECT_TRUE(ports.freed_ports.empty());
  }
  for (const ToolResult& answer :
       {Exited(0, "created|img|x"), Exited(0, "dead|img|x"),
        Exited(1, "",
               "Error response from daemon: No such container: "
               "magician")}) {
    FakeCli cli(ContainerTool::kDocker, {answer});
    FakePorts ports({}, {});
    EXPECT_TRUE(FreePortsUnlessContainerRuns(ManagedFacts(),
                                             ContainerTool::kDocker, {&cli},
                                             ports, last_check)
                    .has_value());
    EXPECT_EQ(ports.freed_ports, (std::vector<uint16_t>{3002}));
  }
}

// Self c1-2050 r1 m4: a runtime that does not answer refuses with a text
// that says what to do, for the runtime the gate asked.
TEST(MagicanContainerRuntime, FreePortsSaysWhatToDoWhenTheRuntimeIsSilent) {
  EXPECT_EQ(FreePortsStateUnknownError(ContainerTool::kDocker),
            "Nothing was freed: Docker isn't answering, so Magican can't "
            "confirm its container is stopped. Start Docker or quit the app "
            "holding the port.");
  EXPECT_EQ(FreePortsStateUnknownError(ContainerTool::kAppleContainer),
            "Nothing was freed: Apple Container isn't answering, so Magican "
            "can't confirm its container is stopped. Start Apple Container or "
            "quit the app holding the port.");
  const PortConflicts last_check = {HeldBy(3002, 11)};
  FakeCli apple(ContainerTool::kAppleContainer,
                {Exited(1, "", "Error: interrupted: XPC connection error")});
  FakePorts ports({}, {});
  EXPECT_EQ(FreePortsUnlessContainerRuns(ManagedFacts(),
                                         ContainerTool::kAppleContainer,
                                         {&apple}, ports, last_check),
            base::unexpected(std::string(kFreePortsAppleNotAnsweringError)));
  EXPECT_TRUE(ports.freed_ports.empty());
}

TEST(MagicanContainerRuntime, FreePortsGateReadsOnlyExplicitAnswers) {
  struct Case {
    ContainerTool tool;
    ToolResult inspect;
    FreePortsGate gate;
  };
  ToolResult unlaunched;
  ToolResult hung = Exited(-1, "exited|img|x");
  hung.timed_out = true;
  constexpr ContainerTool kDocker = ContainerTool::kDocker;
  constexpr ContainerTool kApple = ContainerTool::kAppleContainer;
  const std::vector<Case> cases = {
      {kDocker, Exited(0, "exited|img|x"), FreePortsGate::kMayFree},
      {kDocker, Exited(0, " created |img"), FreePortsGate::kMayFree},
      {kDocker, Exited(0, "dead"), FreePortsGate::kMayFree},
      {kDocker, Exited(0, "running|img|x"), FreePortsGate::kRunning},
      {kDocker, Exited(0, "restarting|img|x"), FreePortsGate::kRunning},
      {kDocker, Exited(0, "paused|img|x"), FreePortsGate::kNotStopped},
      {kDocker, Exited(0, "removing|img|x"), FreePortsGate::kNotStopped},
      // Docker has no "stopped"; an unknown or empty state is not one.
      {kDocker, Exited(0, "stopped|img|x"), FreePortsGate::kUnknown},
      {kDocker, Exited(0, "frozen|img|x"), FreePortsGate::kUnknown},
      {kDocker, Exited(0, "|img|x"), FreePortsGate::kUnknown},
      {kDocker, unlaunched, FreePortsGate::kUnknown},
      {kDocker, hung, FreePortsGate::kUnknown},
      // Only Docker's own words for this very name confirm a missing one:
      // those of `container inspect`, never the untyped inspect's "No such
      // object" (self c1-2050 r1 m2).
      {kDocker, Exited(1, "", "Error: No such container: magician"),
       FreePortsGate::kMayFree},
      {kDocker,
       Exited(1, "", "Error response from daemon: No such container: magician"),
       FreePortsGate::kMayFree},
      {kDocker, Exited(1, "", "Error: No such object: magician"),
       FreePortsGate::kUnknown},
      {kDocker, Exited(1, "", "Error: No such container: magician2"),
       FreePortsGate::kUnknown},
      {kDocker, Exited(1, "Error: No such container: magician", ""),
       FreePortsGate::kUnknown},
      {kDocker,
       Exited(1, "",
              "error during connect: Error: No such container: magician"),
       FreePortsGate::kUnknown},
      {kDocker, Exited(1), FreePortsGate::kUnknown},
      // Apple container.
      {kApple, Exited(0, R"([{"status":"stopped"}])"), FreePortsGate::kMayFree},
      {kApple, Exited(0, R"({"status":{"state":"exited"}})"),
       FreePortsGate::kMayFree},
      {kApple, Exited(0, "[]"), FreePortsGate::kMayFree},
      {kApple, Exited(0, R"([{"status":"running"}])"), FreePortsGate::kRunning},
      {kApple, Exited(0, R"([{"status":"stopping"}])"),
       FreePortsGate::kNotStopped},
      {kApple, Exited(0, R"([{"status":"unknown"}])"), FreePortsGate::kUnknown},
      {kApple, Exited(0, "[{}]"), FreePortsGate::kUnknown},
      {kApple, Exited(0, "{}"), FreePortsGate::kUnknown},
      {kApple, Exited(0, "not json"), FreePortsGate::kUnknown},
      // Self c1-2050 r1 m3: only the exit-0 `[]` confirms a missing Apple
      // container. A notFound error, about ours or anything else, does not.
      {kApple,
       Exited(1, "", R"(Error: notFound: "container magician not found")"),
       FreePortsGate::kUnknown},
      {kApple, Exited(1, "", R"(Error: notFound: "kernel not found")"),
       FreePortsGate::kUnknown},
      {kApple, Exited(1, "[]"), FreePortsGate::kUnknown},
      {kApple, Exited(1, "", "Error: interrupted: XPC connection error"),
       FreePortsGate::kUnknown},
      {kApple, unlaunched, FreePortsGate::kUnknown},
  };
  for (size_t i = 0; i < cases.size(); ++i) {
    EXPECT_EQ(FreePortsGateFor(cases[i].tool, "magician", cases[i].inspect),
              cases[i].gate)
        << i;
  }
  // An empty name confirms nothing.
  EXPECT_EQ(FreePortsGateFor(kDocker, "",
                             Exited(1, "", "Error: No such container: ")),
            FreePortsGate::kUnknown);
}

TEST(MagicanContainerRuntime, StopRunsStop) {
  FakeCli cli(ContainerTool::kAppleContainer, {Exited(1, "", "not running")});
  EXPECT_EQ(
      StopContainer(cli, "box"),
      base::unexpected(std::string("Stopping the container failed (exit 1)")));
  EXPECT_EQ(cli.calls().front(), (Args{"stop", "box"}));
}

// Self x1r2 m1: the managed container's environment holds the API keys, so
// what its start or stop prints never reaches the reply.
constexpr char kKeyLikeOutput[] =
    "Error: env OPENAI_API_KEY=sk-test-0123456789abcdef "
    "ANTHROPIC_API_KEY=sk-ant-test-fedcba9876543210";

TEST(MagicanContainerRuntime, ManagedContainerFailuresAreFixedTexts) {
  FakeCli start_fails(
      ContainerTool::kDocker,
      {Exited(0, "exited|img|x"), Exited(1, kKeyLikeOutput, kKeyLikeOutput)});
  FakePorts ports({}, {});
  const ContainerStartResult start =
      StartContainer(start_fails, {}, ports, &NoCreate);
  ASSERT_FALSE(start.result.has_value());
  EXPECT_EQ(start.result.error(), "Starting the container failed (exit 1)");
  EXPECT_EQ(start.result.error().find("sk-"), std::string::npos);

  FakeCli stop_fails(ContainerTool::kAppleContainer,
                     {Exited(125, kKeyLikeOutput, kKeyLikeOutput)});
  EXPECT_EQ(StopContainer(stop_fails, "magician"),
            base::unexpected(
                std::string("Stopping the container failed (exit 125)")));

  ToolResult unlaunched;
  unlaunched.err = kKeyLikeOutput;
  FakeCli restart_stop(ContainerTool::kDocker,
                       {Exited(0, "running|img|x"), unlaunched});
  EXPECT_EQ(RestartContainer(restart_stop, RuntimeConfig(), ports),
            base::unexpected(
                std::string("Stopping the container failed: the container CLI "
                            "could not be started")));

  ToolResult hung = Exited(-1, kKeyLikeOutput, kKeyLikeOutput);
  hung.timed_out = true;
  FakeCli restart_start(ContainerTool::kDocker,
                        {Exited(0, "running|img|x"), Exited(0), hung});
  EXPECT_EQ(RestartContainer(restart_start, RuntimeConfig(), ports),
            base::unexpected(std::string(
                "Starting the container failed: timed out after 120 seconds")));
}

TEST(MagicanContainerRuntime, RestartStopsThenStarts) {
  FakePorts ports({}, {});
  FakeCli running(ContainerTool::kDocker,
                  {Exited(0, "running|img|x"), Exited(0), Exited(0)});
  EXPECT_TRUE(RestartContainer(running, RuntimeConfig(), ports).has_value());
  ASSERT_EQ(running.calls().size(), 3u);
  EXPECT_EQ(running.calls()[1], (Args{"stop", "magician"}));
  EXPECT_EQ(running.calls()[2], (Args{"start", "magician"}));
  EXPECT_EQ(ports.probes, 1);

  FakeCli stopped(ContainerTool::kDocker, {Exited(0, "exited"), Exited(0)});
  EXPECT_TRUE(RestartContainer(stopped, RuntimeConfig(), ports).has_value());
  EXPECT_EQ(stopped.calls().size(), 2u);
  EXPECT_EQ(ports.probes, 2);

  FakeCli missing(ContainerTool::kDocker, {Exited(1)});
  EXPECT_EQ(RestartContainer(missing, RuntimeConfig(), ports),
            base::unexpected(std::string(
                "Cannot restart existing container 'magician': NotFound")));
  EXPECT_EQ(ports.probes, 2);
  EXPECT_EQ(ports.checks, 0);
}

// C1 12:25: the container's own binding is gone after its stop, so a port
// still held after the settle is another app's. The start does not run, and
// the container stays stopped.
TEST(MagicanContainerRuntime, RestartProbesAfterTheStopAndStartsNothing) {
  FakePorts ports({HeldBy(3002, 11)}, {});
  FakeCli running(
      ContainerTool::kDocker,
      {Exited(0, "running|img|x"), Exited(0), Exited(0, "exited|img|x")});
  EXPECT_EQ(RestartContainer(running, RuntimeConfig(), ports),
            base::unexpected(
                std::string("Port 3002 is already in use by another app")));
  ASSERT_EQ(running.calls().size(), 3u);
  EXPECT_EQ(running.calls()[1], (Args{"stop", "magician"}));
  EXPECT_EQ(running.calls()[2].front(), "inspect");
  EXPECT_EQ(ports.probes, 1);
  EXPECT_EQ(ports.checks, 1);

  // A failed stop is answered before any probe.
  FakePorts unprobed({}, {});
  FakeCli stop_fails(ContainerTool::kDocker,
                     {Exited(0, "running|img|x"), Exited(1)});
  EXPECT_FALSE(
      RestartContainer(stop_fails, RuntimeConfig(), unprobed).has_value());
  EXPECT_EQ(unprobed.probes, 0);
}

// C1, 3 Dec 00:05: a port the probe cannot check would fail the pre-flight
// after the stop. The restart is refused before any CLI call, so the
// container keeps running, and nothing is offered for freeing.
TEST(MagicanContainerRuntime, RestartRefusesAPortItCannotCheckBeforeTheStop) {
  FakePorts ports({}, {});
  ports.first_unknown = 3003;
  FakeCli cli(ContainerTool::kDocker, {});
  EXPECT_EQ(RestartContainer(cli, RuntimeConfig(), ports),
            base::unexpected(std::string("Can't check port 3003")));
  EXPECT_TRUE(cli.calls().empty());
  EXPECT_EQ(ports.unknown_probes, 1);
  EXPECT_EQ(ports.probes, 0);
  EXPECT_EQ(ports.checks, 0);
  EXPECT_TRUE(ports.freed_ports.empty());
}

// C1 15:30: after the stop the container is running again (its restart
// policy, say) and its own record publishes the configured ports: already
// running, so the restart answers success without a second `start`. Who
// holds the port is never asked (self c1-1530 r1 I1).
TEST(MagicanContainerRuntime, RestartFindingOurContainerServingStartsNothing) {
  FakePorts ports({HeldBy(3002, 10, kDockerBackend, "Docker")}, {});
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, "running|img|x"), Exited(0),
               Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)});
  EXPECT_TRUE(RestartContainer(cli, RuntimeConfig(), ports).has_value());
  ASSERT_EQ(cli.calls().size(), 4u);
  EXPECT_EQ(cli.calls()[1], (Args{"stop", "magician"}));
  EXPECT_EQ(cli.calls()[2].front(), "inspect");
  EXPECT_EQ(cli.calls()[3],
            PublishedPortsArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(ports.checks, 0);
  EXPECT_TRUE(ports.freed_ports.empty());
}

// Self c1-2050 r1 m5: recreate_loopback runs only for a running managed
// container whose record is exposed, and only with a magician.toml that
// loads. Each refusal is a fixed text after the inspects alone: no stop,
// rm or run.
TEST(MagicanContainerRuntime, RecreateLoopbackNeedsARunningExposedContainer) {
  const RuntimeConfig config;
  FakeCli exposed(ContainerTool::kDocker,
                  {Exited(0, "running|img|x"), Exited(0, kExposedDockerPorts)});
  EXPECT_EQ(RecreateLoopbackRefusal(exposed, config, /*config_loads=*/true),
            std::nullopt);
  ASSERT_EQ(exposed.calls().size(), 2u);
  EXPECT_EQ(exposed.calls()[0],
            InspectArgs(ContainerTool::kDocker, "magician"));
  EXPECT_EQ(exposed.calls()[1],
            PublishedPortsArgs(ContainerTool::kDocker, "magician"));

  // magician.toml that does not load: nothing runs at all.
  FakeCli unused(ContainerTool::kDocker, {});
  EXPECT_EQ(RecreateLoopbackRefusal(unused, config, /*config_loads=*/false),
            kRecreateLoopbackConfigError);
  EXPECT_TRUE(unused.calls().empty());

  ToolResult unlaunched;
  struct Case {
    std::vector<ToolResult> answers;
    const char* refusal;
  };
  const std::vector<Case> cases = {
      // Already on this Mac only: a stale page, or a second window.
      {{Exited(0, "running|img|x"), Exited(0, kOurDockerPorts)},
       kRecreateLoopbackNotExposedError},
      // A record with no host address is not known to be exposed (I1).
      {{Exited(0, "running|img|x"),
        Exited(0, R"({"3002/tcp":[{"HostIp":"","HostPort":"3002"}],)"
                  R"("3003/tcp":[{"HostPort":"3003"}]})")},
       kRecreateLoopbackNotExposedError},
      {{Exited(0, "running|img|x"), Exited(1)},
       kRecreateLoopbackUnreadableError},
      {{Exited(0, "running|img|x"), Exited(0, "not json")},
       kRecreateLoopbackUnreadableError},
      {{Exited(0, "exited|img|x")}, kRecreateLoopbackNotRunningError},
      {{Exited(0, "restarting|img|x")}, kRecreateLoopbackNotRunningError},
      {{Exited(1, "", "Error: No such object: magician")},
       kRecreateLoopbackNoContainerError},
      {{unlaunched}, kRecreateLoopbackUnreadableError},
  };
  for (size_t i = 0; i < cases.size(); ++i) {
    FakeCli cli(ContainerTool::kDocker,
                std::deque<ToolResult>(cases[i].answers.begin(),
                                       cases[i].answers.end()));
    EXPECT_EQ(RecreateLoopbackRefusal(cli, config, /*config_loads=*/true),
              cases[i].refusal)
        << i;
    EXPECT_EQ(cli.calls().size(), cases[i].answers.size()) << i;
  }

  // Apple container: the one inspect gives the state and the record.
  FakeCli apple(
      ContainerTool::kAppleContainer,
      {Exited(0, R"([{"status":"running","configuration":{"publishedPorts":[)"
                 R"({"hostAddress":"0.0.0.0","hostPort":3002,)"
                 R"("containerPort":3002},)"
                 R"({"hostAddress":"127.0.0.1","hostPort":3003,)"
                 R"("containerPort":3003}]}}])")});
  EXPECT_EQ(RecreateLoopbackRefusal(apple, config, /*config_loads=*/true),
            std::nullopt);
  EXPECT_EQ(apple.calls().size(), 1u);
  FakeCli apple_unknown(
      ContainerTool::kAppleContainer,
      {Exited(0, R"([{"status":"running","configuration":{"publishedPorts":[)"
                 R"({"hostPort":3002,"containerPort":3002},)"
                 R"({"hostPort":3003,"containerPort":3003}]}}])")});
  EXPECT_EQ(
      RecreateLoopbackRefusal(apple_unknown, config, /*config_loads=*/true),
      kRecreateLoopbackNotExposedError);
}

std::string JsonOf(base::ValueView value) {
  std::optional<std::string> json = base::WriteJson(value);
  CHECK(json);
  return std::move(*json);
}

// Docker's {{json .Mounts}}: /data from `source`, of `type`, and the
// managed container's /keyring.
std::string DockerMounts(std::string_view type, std::string_view source) {
  return JsonOf(base::ListValue()
                    .Append(base::DictValue()
                                .Set("Type", type)
                                .Set("Source", source)
                                .Set("Destination", "/data")
                                .Set("RW", true))
                    .Append(base::DictValue()
                                .Set("Type", "bind")
                                .Set("Source", "/custody/state")
                                .Set("Destination", "/keyring")
                                .Set("RW", true)));
}

// Apple container's inspect of a running container with `mounts`, beside
// an environment that holds a key.
std::string AppleRecord(base::ListValue mounts) {
  return JsonOf(base::ListValue().Append(
      base::DictValue()
          .Set("status", "running")
          .Set("configuration",
               base::DictValue()
                   .Set("initProcess",
                        base::DictValue().Set("environment",
                                              base::ListValue().Append(
                                                  "OPENAI_API_KEY=sk-test-0")))
                   .Set("mounts", std::move(mounts)))));
}

base::DictValue AppleMount(std::string_view source,
                           std::string_view destination) {
  return base::DictValue()
      .Set("source", source)
      .Set("destination", destination)
      .Set("options", base::ListValue());
}

// C1, 3 Dec 06:10: the running container's /data against the folder a
// share is for. The create mounts the folder with every symlink resolved
// (/var is /private/var on macOS), so `real_notes_` is what a record says.
class MagicanDataMountTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(temp_.CreateUniqueTempDir());
    notes_ = temp_.GetPath().Append("Notes");
    ASSERT_TRUE(base::CreateDirectory(notes_));
    ASSERT_TRUE(base::CreateDirectory(temp_.GetPath().Append("Other")));
    real_notes_ = base::MakeAbsoluteFilePath(notes_);
    real_other_ = base::MakeAbsoluteFilePath(temp_.GetPath().Append("Other"));
    ASSERT_FALSE(real_notes_.empty());
    ASSERT_FALSE(real_other_.empty());
  }

  // The check of Docker's answer `out` against `expected`.
  DataMountCheck Docker(std::string out, const base::FilePath& expected) {
    FakeCli cli(ContainerTool::kDocker, {Exited(0, std::move(out))});
    return ManagedContainerDataMount(cli, "magician", expected);
  }

  base::ScopedTempDir temp_;
  base::FilePath notes_;
  base::FilePath real_notes_;
  base::FilePath real_other_;
};

TEST_F(MagicanDataMountTest, DockerMatchesOnlyTheExpectedBindMount) {
  FakeCli cli(ContainerTool::kDocker,
              {Exited(0, DockerMounts("bind", real_notes_.value()))});
  EXPECT_EQ(ManagedContainerDataMount(cli, "magician", notes_),
            DataMountCheck::kMatches);
  ASSERT_EQ(cli.calls().size(), 1u);
  EXPECT_EQ(cli.calls()[0], (Args{"container", "inspect", "--format",
                                  "{{json .Mounts}}", "magician"}));

  // `expected` through a symlink, and a source with a trailing separator.
  const base::FilePath link = temp_.GetPath().Append("Link");
  ASSERT_TRUE(base::CreateSymbolicLink(notes_, link));
  EXPECT_EQ(Docker(DockerMounts("bind", real_notes_.value()), link),
            DataMountCheck::kMatches);
  EXPECT_EQ(Docker(DockerMounts("bind", real_notes_.value() + "/"), notes_),
            DataMountCheck::kMatches);

  // Another folder, or a volume, at /data.
  EXPECT_EQ(Docker(DockerMounts("bind", real_other_.value()), notes_),
            DataMountCheck::kDiffers);
  EXPECT_EQ(Docker(DockerMounts("volume", real_notes_.value()), notes_),
            DataMountCheck::kDiffers);
  // The source is compared as the record says, never resolved.
  EXPECT_EQ(Docker(DockerMounts("bind", link.value()), notes_),
            DataMountCheck::kDiffers);
}

TEST_F(MagicanDataMountTest, DockerWithoutADataMountDiffers) {
  EXPECT_EQ(Docker("[]", notes_), DataMountCheck::kDiffers);
  EXPECT_EQ(Docker(JsonOf(base::ListValue().Append(
                       base::DictValue()
                           .Set("Type", "bind")
                           .Set("Source", real_notes_.value())
                           .Set("Destination", "/keyring"))),
                   notes_),
            DataMountCheck::kDiffers);
}

TEST_F(MagicanDataMountTest, UnreadableDockerMountsAreUnknown) {
  const std::string source = real_notes_.value();
  for (const std::string& out : {
           std::string("not json"),
           std::string("{}"),
           std::string("[1]"),
           std::string("null"),
           // An entry without its destination: it may be /data.
           JsonOf(base::ListValue().Append(
               base::DictValue().Set("Type", "bind").Set("Source", source))),
           // /data without its source.
           JsonOf(base::ListValue().Append(base::DictValue()
                                               .Set("Type", "bind")
                                               .Set("Destination", "/data"))),
           // /data twice.
           JsonOf(base::ListValue()
                      .Append(base::DictValue()
                                  .Set("Type", "bind")
                                  .Set("Source", source)
                                  .Set("Destination", "/data"))
                      .Append(base::DictValue()
                                  .Set("Type", "bind")
                                  .Set("Source", real_other_.value())
                                  .Set("Destination", "/data/"))),
       }) {
    EXPECT_EQ(Docker(out, notes_), DataMountCheck::kUnknown) << out;
  }

  // The CLI fails (no such container), times out or cannot start.
  ToolResult hung = Exited(-1);
  hung.timed_out = true;
  for (const ToolResult& result :
       {Exited(1, DockerMounts("bind", source)), hung, ToolResult()}) {
    FakeCli cli(ContainerTool::kDocker, {result});
    EXPECT_EQ(ManagedContainerDataMount(cli, "magician", notes_),
              DataMountCheck::kUnknown);
  }
}

// A folder that cannot be resolved, or no container name: unknown, and
// no CLI runs.
TEST_F(MagicanDataMountTest, AnExpectedFolderThatCannotBeResolvedIsUnknown) {
  for (const base::FilePath& expected :
       {temp_.GetPath().Append("Missing"), base::FilePath("Notes"),
        base::FilePath()}) {
    FakeCli cli(ContainerTool::kDocker, {});
    EXPECT_EQ(ManagedContainerDataMount(cli, "magician", expected),
              DataMountCheck::kUnknown)
        << expected;
    EXPECT_TRUE(cli.calls().empty());
  }
  FakeCli cli(ContainerTool::kDocker, {});
  EXPECT_EQ(ManagedContainerDataMount(cli, "", notes_),
            DataMountCheck::kUnknown);
  EXPECT_TRUE(cli.calls().empty());
}

TEST_F(MagicanDataMountTest, AppleReadsConfigurationMounts) {
  base::ListValue ours;
  ours.Append(AppleMount(real_notes_.value(), "/data"));
  ours.Append(AppleMount("/custody/state", "/keyring"));
  FakeCli cli(ContainerTool::kAppleContainer,
              {Exited(0, AppleRecord(std::move(ours)))});
  EXPECT_EQ(ManagedContainerDataMount(cli, "magician", notes_),
            DataMountCheck::kMatches);
  ASSERT_EQ(cli.calls().size(), 1u);
  EXPECT_EQ(cli.calls()[0], (Args{"inspect", "magician"}));

  base::ListValue other;
  other.Append(AppleMount(real_other_.value(), "/data"));
  FakeCli moved(ContainerTool::kAppleContainer,
                {Exited(0, AppleRecord(std::move(other)))});
  EXPECT_EQ(ManagedContainerDataMount(moved, "magician", notes_),
            DataMountCheck::kDiffers);

  FakeCli none(ContainerTool::kAppleContainer,
               {Exited(0, AppleRecord(base::ListValue()))});
  EXPECT_EQ(ManagedContainerDataMount(none, "magician", notes_),
            DataMountCheck::kDiffers);
}

// A record without configuration.mounts, or not one container, is not
// known: Apple's shape is checked only as far as the keyring's custody
// check reads it.
TEST_F(MagicanDataMountTest, AppleWithoutItsMountsIsUnknown) {
  const std::string one = AppleRecord(base::ListValue());
  for (const std::string& out : {
           std::string(R"([{"status":"running","configuration":{)"
                       R"("publishedPorts":[]}}])"),
           std::string(R"([{"status":"running"}])"),
           std::string("[]"),
           base::StrCat({"[", one.substr(1, one.size() - 2), ",",
                         one.substr(1, one.size() - 2), "]"}),
           std::string("not json"),
       }) {
    FakeCli cli(ContainerTool::kAppleContainer, {Exited(0, out)});
    EXPECT_EQ(ManagedContainerDataMount(cli, "magician", notes_),
              DataMountCheck::kUnknown)
        << out;
  }
}

// C1, 3 Dec 06:10: a share with a mismatched mount is refused, and one
// whose mount cannot be read too; each with a fixed text that carries
// nothing of the output.
TEST_F(MagicanDataMountTest, AShareWithAMismatchedMountIsRefused) {
  FakeCli same(ContainerTool::kDocker,
               {Exited(0, DockerMounts("bind", real_notes_.value()))});
  EXPECT_EQ(ShareDataMountRefusal(same, "magician", notes_), std::nullopt);

  FakeCli moved(ContainerTool::kDocker,
                {Exited(0, DockerMounts("bind", real_other_.value()))});
  EXPECT_EQ(ShareDataMountRefusal(moved, "magician", notes_),
            kShareDataMountRefusalText);

  base::ListValue other;
  other.Append(AppleMount(real_other_.value(), "/data"));
  FakeCli apple(ContainerTool::kAppleContainer,
                {Exited(0, AppleRecord(std::move(other)))});
  EXPECT_EQ(ShareDataMountRefusal(apple, "magician", notes_),
            kShareDataMountRefusalText);

  FakeCli unreadable(ContainerTool::kAppleContainer,
                     {Exited(0, R"([{"status":"running"}])")});
  EXPECT_EQ(ShareDataMountRefusal(unreadable, "magician", notes_),
            kShareDataMountRefusalText);
  FakeCli gone(ContainerTool::kDocker, {Exited(1)});
  EXPECT_EQ(ShareDataMountRefusal(gone, "magician", notes_),
            kShareDataMountRefusalText);
}

}  // namespace
}  // namespace magican::runtime
