// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/container_runtime.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <utility>

#include "base/check.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/logging.h"
#include "base/mac/mac_util.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "build/build_config.h"
#include "chrome/browser/magican/runtime/runtime_facts.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"

namespace magican::runtime {
namespace {

constexpr std::array<std::string_view, 3> kDockerPaths = {
    "/opt/homebrew/bin/docker", "/usr/local/bin/docker",
    "/Applications/Docker.app/Contents/Resources/bin/docker"};
constexpr std::array<std::string_view, 2> kAppleContainerPaths = {
    "/opt/homebrew/bin/container", "/usr/local/bin/container"};

// get_string_path (apple.rs:465-471): the leaf must be a string.
const std::string* StringAt(const base::Value& value,
                            std::initializer_list<std::string_view> path) {
  const base::Value* current = &value;
  for (std::string_view key : path) {
    if (!current->is_dict()) {
      return nullptr;
    }
    current = current->GetDict().Find(key);
    if (!current) {
      return nullptr;
    }
  }
  return current->is_string() ? &current->GetString() : nullptr;
}

// The first `|` field of `docker inspect --format`'s output, trimmed.
std::string_view DockerStateOf(std::string_view out) {
  const std::string_view trimmed =
      base::TrimWhitespaceASCII(out, base::TRIM_ALL);
  return base::TrimWhitespaceASCII(trimmed.substr(0, trimmed.find('|')),
                                   base::TRIM_ALL);
}

// The first status path of an Apple inspect item that is a string
// (apple.rs:423-440), or null.
const std::string* AppleStateOf(const base::Value& item) {
  const std::string* raw = StringAt(item, {"status", "state"});
  if (!raw) {
    raw = StringAt(item, {"status"});
  }
  if (!raw) {
    raw = StringAt(item, {"State", "Status"});
  }
  if (!raw) {
    raw = StringAt(item, {"state", "status"});
  }
  return raw;
}

// first_json_item (apple.rs:472-474): the first array item, else the value
// itself.
const base::Value& FirstJsonItem(const base::Value& json) {
  if (json.is_list() && !json.GetList().empty()) {
    return json.GetList().front();
  }
  return json;
}

// parse_container_info's status (apple.rs:434-448), for one inspect item:
// ParseAppleInspect's answer, read by ParseAppleRecord too.
base::expected<ContainerStatus, std::string> AppleStatusOf(
    std::string_view name,
    const base::Value& item) {
  const std::string* raw = AppleStateOf(item);
  const std::string_view state = raw ? std::string_view(*raw) : "";
  if (state == "running") {
    return ContainerStatus::kRunning;
  }
  if (state == "restarting") {
    return ContainerStatus::kRestarting;
  }
  if (state == "exited" || state == "stopped") {
    return ContainerStatus::kStopped;
  }
  // Tauri appends {status_raw:?}. `container inspect` describes the managed
  // container, whose environment holds the API keys, so no byte of its
  // output is passed on: the name is the configured one (X3 I1).
  return base::unexpected(
      base::StrCat({"Unknown Apple Container state for ", name}));
}

// Docker's own words for a missing container, each followed by the name
// inspected (self c1-1530 r2 m1): the newer CLI's and the older one's. The
// gate's `container inspect` never says "No such object", which is the
// untyped inspect's (self c1-2050 r1 m2).
constexpr auto kDockerNotFoundPrefixes = std::to_array<std::string_view>({
    "Error: No such container: ",
    "Error response from daemon: No such container: ",
});

// container_info's four fields (docker.rs:302): the state, the image
// reference, the creation time and the image id. The state is all that
// ParseDockerInspect and the free_ports gate read; ReadContainerRecord reads
// the full record.
constexpr char kDockerInspectFormat[] =
    "{{.State.Status}}|{{.Config.Image}}|{{.Created}}|{{.Image}}|{{.Id}}|"
    "{{with .Config.Labels}}"
    "{{index . \"ai.magicbeans.magican.backend-update\"}}{{end}}";

// The free_ports gate for one state the CLI named. Apple container calls
// an exited container stopped (ParseAppleInspect); Docker has no such
// state.
FreePortsGate FreePortsGateForState(ContainerTool tool,
                                    std::string_view state) {
  if (state == "exited" || state == "created" || state == "dead" ||
      (tool == ContainerTool::kAppleContainer && state == "stopped")) {
    return FreePortsGate::kMayFree;
  }
  if (state == "running" || state == "restarting") {
    return FreePortsGate::kRunning;
  }
  if (state == "paused" || state == "removing" || state == "stopping") {
    return FreePortsGate::kNotStopped;
  }
  return FreePortsGate::kUnknown;
}

bool StatIs(const base::FilePath& path, bool executable) {
  struct stat info = {};
  if (stat(path.value().c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
    return false;
  }
  return !executable || (info.st_mode & 0111) != 0;
}

bool IsFile(const base::FilePath& path) {
  return StatIs(path, /*executable=*/false);
}

bool IsExecutableFile(const base::FilePath& path) {
  return StatIs(path, /*executable=*/true);
}

std::string DisplayCommand(ContainerTool tool,
                           const std::vector<std::string>& args) {
  return base::StrCat(
      {ContainerToolCommand(tool), " ", base::JoinString(args, " ")});
}

constexpr char kStartingTheContainer[] = "Starting the container";

// A start or stop of the managed container, whose environment holds the API
// keys of its create (self x1r2 m1): a failure is KeyedContainerFailure's
// fixed text, never a line the CLI printed.
ContainerResult RunOnManagedContainer(ContainerCli& cli,
                                      std::string_view operation,
                                      const std::vector<std::string>& args) {
  const ToolResult result = cli.Run(args, kContainerCommandTimeout);
  if (!result.success()) {
    return base::unexpected(
        KeyedContainerFailure(operation, result, kContainerCommandTimeout));
  }
  return base::ok();
}

// The pids behind a port refusal, for the local log only (C1, 2 Dec 15:30):
// never in a reply or the page's event. Nothing else about a holder is
// logged.
void LogPortHolders(base::span<const PortConflict> conflicts) {
  for (const PortConflict& conflict : conflicts) {
    for (const PortHolder& holder : conflict.holders) {
      LOG(WARNING) << "magican runtime: port " << conflict.port
                   << " is held by pid " << holder.pid;
    }
  }
}

}  // namespace

ContainerTool DetectContainerTool(bool arm64, int macos_major) {
  return arm64 && macos_major >= 26 ? ContainerTool::kAppleContainer
                                    : ContainerTool::kDocker;
}

ContainerTool DetectContainerTool() {
#if defined(ARCH_CPU_ARM64)
  constexpr bool kArm64 = true;
#else
  constexpr bool kArm64 = false;
#endif
  return DetectContainerTool(kArm64, base::mac::MacOSMajorVersion());
}

std::string_view ContainerToolName(ContainerTool tool) {
  switch (tool) {
    case ContainerTool::kAppleContainer:
      return "Apple Container";
    case ContainerTool::kDocker:
      return "Docker";
  }
  return "Docker";
}

std::string_view ContainerToolCommand(ContainerTool tool) {
  switch (tool) {
    case ContainerTool::kAppleContainer:
      return "container";
    case ContainerTool::kDocker:
      return "docker";
  }
  return "docker";
}

base::FilePath ResolveToolProgram(
    ContainerTool tool,
    const std::optional<std::string>& path_env,
    base::FunctionRef<bool(const base::FilePath&)> is_file,
    base::FunctionRef<bool(const base::FilePath&)> is_executable) {
  const base::span<const std::string_view> fixed =
      tool == ContainerTool::kAppleContainer
          ? base::span<const std::string_view>(kAppleContainerPaths)
          : base::span<const std::string_view>(kDockerPaths);
  for (std::string_view candidate : fixed) {
    const base::FilePath path(candidate);
    if (is_file(path)) {
      return path;
    }
  }
  if (!path_env) {
    return base::FilePath();
  }
  for (std::string_view dir : base::SplitStringPiece(
           *path_env, ":", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    const base::FilePath directory(dir);
    if (!directory.IsAbsolute()) {
      continue;
    }
    const base::FilePath path =
        directory.AppendASCII(ContainerToolCommand(tool));
    if (is_executable(path)) {
      return path;
    }
  }
  return base::FilePath();
}

base::FilePath ResolveToolProgram(ContainerTool tool) {
  return ResolveToolProgram(tool, base::Environment::Create()->GetVar("PATH"),
                            &IsFile, &IsExecutableFile);
}

base::FilePath ResolveGateProgram(
    ContainerTool tool,
    const base::FilePath& home,
    const std::optional<std::string>& path_env,
    base::FunctionRef<bool(const base::FilePath&)> is_file,
    base::FunctionRef<bool(const base::FilePath&)> is_executable) {
  base::FilePath program =
      ResolveToolProgram(tool, path_env, is_file, is_executable);
  if (!program.empty() || tool != ContainerTool::kDocker) {
    return program;
  }
  for (const base::FilePath& directory : UserDockerBinDirectories(home)) {
    const base::FilePath path =
        directory.AppendASCII(ContainerToolCommand(tool));
    if (is_executable(path)) {
      return path;
    }
  }
  return base::FilePath();
}

base::FilePath ResolveGateProgram(ContainerTool tool,
                                  const base::FilePath& home) {
  return ResolveGateProgram(tool, home,
                            base::Environment::Create()->GetVar("PATH"),
                            &IsFile, &IsExecutableFile);
}

std::vector<std::string> InspectArgs(ContainerTool tool,
                                     std::string_view name) {
  if (tool == ContainerTool::kDocker) {
    return {"inspect", "--format", kDockerInspectFormat, std::string(name)};
  }
  return {"inspect", std::string(name)};
}

std::vector<std::string> GateInspectArgs(ContainerTool tool,
                                         std::string_view name) {
  if (tool == ContainerTool::kDocker) {
    return {"container", "inspect", "--format", kDockerInspectFormat,
            std::string(name)};
  }
  return InspectArgs(tool, name);
}

std::vector<std::string> StartExistingArgs(std::string_view name) {
  return {"start", std::string(name)};
}

std::vector<std::string> StopArgs(std::string_view name) {
  return {"stop", std::string(name)};
}

std::vector<std::string> TagArgs(ContainerTool tool,
                                 std::string_view image,
                                 std::string_view new_tag) {
  if (tool == ContainerTool::kDocker) {
    return {"tag", std::string(image), std::string(new_tag)};
  }
  return {"image", "tag", std::string(image), std::string(new_tag)};
}

std::vector<std::string> HostRelayArgs(std::string_view name,
                                       std::string_view worker) {
  return {
      "exec", "--interactive",    std::string(name), "/usr/bin/python3", "-u",
      "-c",   std::string(worker)};
}

ContainerStatus ParseDockerInspect(std::string_view out) {
  const std::string_view state = DockerStateOf(out);
  if (state == "running") {
    return ContainerStatus::kRunning;
  }
  if (state == "restarting") {
    return ContainerStatus::kRestarting;
  }
  return ContainerStatus::kStopped;
}

base::expected<ContainerStatus, std::string> ParseAppleInspect(
    std::string_view name,
    std::string_view out) {
  const std::optional<base::Value> json =
      base::JSONReader::Read(out, base::JSON_PARSE_RFC);
  if (!json) {
    return base::unexpected(base::StrCat(
        {"Failed to parse container inspect JSON for '", name, "'"}));
  }
  return AppleStatusOf(name, FirstJsonItem(*json));
}

ContainerRecord ParseDockerRecord(std::string_view out) {
  // Keep empty fields so the optional label cannot shift the preceding fields.
  const std::vector<std::string_view> parts = base::SplitStringPiece(
      out, "|", base::TRIM_WHITESPACE, base::SPLIT_WANT_ALL);
  ContainerRecord record;
  record.status = ParseDockerInspect(out);
  if (parts.size() > 1) {
    record.image = std::string(parts[1]);
  }
  if (parts.size() > 2) {
    record.created_at = std::string(parts[2]);
  }
  if (parts.size() > 3) {
    record.image_id = std::string(parts[3]);
  }
  if (parts.size() > 4) {
    record.container_id = std::string(parts[4]);
  }
  if (parts.size() > 5 && parts[5] != "<no value>") {
    record.update_label = std::string(parts[5]);
  }
  return record;
}

base::expected<ContainerRecord, std::string> ParseAppleRecord(
    std::string_view name,
    std::string_view out) {
  const std::optional<base::Value> json =
      base::JSONReader::Read(out, base::JSON_PARSE_RFC);
  if (!json) {
    return base::unexpected(base::StrCat(
        {"Failed to parse container inspect JSON for '", name, "'"}));
  }
  const base::Value& item = FirstJsonItem(*json);
  const base::expected<ContainerStatus, std::string> status =
      AppleStatusOf(name, item);
  if (!status.has_value()) {
    return base::unexpected(status.error());
  }
  // Read the reference separately from the descriptor of the actual image.
  ContainerRecord record;
  record.status = *status;
  const std::string* image =
      StringAt(item, {"configuration", "image", "reference"});
  if (!image) {
    image = StringAt(item, {"configuration", "image"});
  }
  if (!image) {
    image = StringAt(item, {"configuration", "imageReference"});
  }
  if (!image) {
    image = StringAt(item, {"image"});
  }
  if (!image) {
    image = StringAt(item, {"Config", "Image"});
  }
  if (image) {
    record.image = *image;
  }
  const std::string* created =
      StringAt(item, {"configuration", "creationDate"});
  if (!created) {
    created = StringAt(item, {"created"});
  }
  if (!created) {
    created = StringAt(item, {"createdAt"});
  }
  if (!created) {
    created = StringAt(item, {"Created"});
  }
  if (created) {
    record.created_at = *created;
  }
  if (const auto* configuration =
          item.is_dict() ? item.GetDict().FindDict("configuration") : nullptr) {
    if (record.created_at.empty()) {
      if (auto numeric_date = configuration->FindDouble("creationDate");
          numeric_date && *numeric_date > 0) {
        record.created_at = base::NumberToString(*numeric_date);
      }
    }
    if (const auto* labels = configuration->FindDict("labels")) {
      if (const auto* label = labels->FindString(kContainerUpdateLabel)) {
        record.update_label = *label;
      }
    }
  }
  if (const auto* digest =
          StringAt(item, {"configuration", "image", "descriptor", "digest"})) {
    record.image_id = *digest;
  }
  return record;
}

std::string_view ContainerStatusName(ContainerStatus status) {
  switch (status) {
    case ContainerStatus::kRunning:
      return "Running";
    case ContainerStatus::kStopped:
      return "Stopped";
    case ContainerStatus::kRestarting:
      return "Restarting";
    case ContainerStatus::kNotFound:
      return "NotFound";
  }
  return "NotFound";
}

base::DictValue ContainerStatusFor(std::optional<ContainerTool> tool,
                                   const ManagedContainerStatus& container,
                                   const RuntimeConfig& config) {
  // The container placement is the managed one, so runtime_managed is true
  // (runtime_stack_managed, commands.rs:200).
  if (!tool) {
    return base::DictValue()
        .Set("container_running", false)
        .Set("container_status", "NoRuntime")
        .Set("runtime_name", "none")
        .Set("image", config.container_image)
        .Set("health", "unknown")
        .Set("needs_setup", true)
        .Set("runtime_managed", true)
        .Set("exposed_on_network", false)
        .Set("lan_shared", false)
        .Set("status_text", base::Value());
  }
  const ContainerStatus status = container.status;
  const bool running = status == ContainerStatus::kRunning;
  const bool exposed = running && container.exposed_on_network;
  const bool shared = running && container.lan_shared;
  base::Value status_text;
  if (exposed) {
    status_text = base::Value(container.loopback_taken
                                  ? kRunningExposedLoopbackTakenStatusText
                                  : kRunningExposedStatusText);
  } else if (shared) {
    status_text = base::Value(container.loopback_taken
                                  ? kRunningSharedLoopbackTakenStatusText
                                  : kRunningSharedStatusText);
  }
  return base::DictValue()
      .Set("container_running", running)
      .Set("container_status", ContainerStatusName(status))
      .Set("runtime_name", ContainerToolName(*tool))
      .Set("image", config.container_image)
      .Set("health", running ? "checking" : "stopped")
      .Set("needs_setup", status == ContainerStatus::kNotFound)
      .Set("runtime_managed", true)
      .Set("exposed_on_network", exposed)
      .Set("lan_shared", shared)
      .Set("status_text", std::move(status_text));
}

SystemContainerCli::SystemContainerCli(ContainerTool tool,
                                       base::FilePath program)
    : tool_(tool), program_(std::move(program)) {}

SystemContainerCli::~SystemContainerCli() = default;

ContainerTool SystemContainerCli::tool() const {
  return tool_;
}

ToolResult SystemContainerCli::Run(const std::vector<std::string>& args,
                                   base::TimeDelta timeout) {
  return RunTool(program_, args, timeout);
}

std::string ToolCommandFailure(ContainerTool tool,
                               const std::vector<std::string>& args,
                               const ToolResult& result,
                               base::TimeDelta timeout) {
  const std::string command = DisplayCommand(tool, args);
  if (!result.launched) {
    return base::StrCat({"Failed to execute `", command,
                         "`: the program could not be started"});
  }
  if (result.timed_out) {
    return base::StrCat({"`", command, "` timed out after ",
                         base::NumberToString(timeout.InSeconds()),
                         " seconds"});
  }
  return base::StrCat({"`", command, "` failed (exit ",
                       base::NumberToString(result.exit_code),
                       "): ", FirstLine(result.err)});
}

std::string KeyedContainerFailure(std::string_view operation,
                                  const ToolResult& result,
                                  base::TimeDelta timeout) {
  if (!result.launched) {
    return base::StrCat(
        {operation, " failed: the container CLI could not be started"});
  }
  if (result.timed_out) {
    return base::StrCat({operation, " failed: timed out after ",
                         base::NumberToString(timeout.InSeconds()),
                         " seconds"});
  }
  return base::StrCat({operation, " failed (exit ",
                       base::NumberToString(result.exit_code), ")"});
}

namespace {

// InspectContainer's reading of the result of InspectArgs(tool, name).
base::expected<ContainerStatus, std::string> InspectedStatus(
    ContainerTool tool,
    std::string_view name,
    const ToolResult& result) {
  if (!result.launched) {
    return base::unexpected(std::string(
        "Failed to inspect container: the program could not be started"));
  }
  if (result.timed_out) {
    return base::unexpected(base::StrCat(
        {"Failed to inspect container: timed out after ",
         base::NumberToString(kInspectTimeout.InSeconds()), " seconds"}));
  }
  if (result.exit_code != 0) {
    return ContainerStatus::kNotFound;
  }
  if (tool == ContainerTool::kDocker) {
    return ParseDockerInspect(result.out);
  }
  return ParseAppleInspect(name, result.out);
}

// Whether a failed inspect (ReadContainerRecord) says the container `name`
// is missing, as Tauri's container_info told that from a CLI that cannot
// answer (docker.rs:310-328; apple.rs:351-373). Docker says so on a line of
// its stderr. Apple Container's inspect does not, so its list is asked,
// once, and only here: missing when the list answers and has no such name.
// None of the output is passed on.
bool InspectSaysMissing(ContainerCli& cli,
                        std::string_view name,
                        const ToolResult& failed) {
  if (cli.tool() == ContainerTool::kDocker) {
    for (std::string_view line : base::SplitStringPiece(
             failed.err, "\n", base::TRIM_WHITESPACE,
             base::SPLIT_WANT_NONEMPTY)) {
      if (line.ends_with(
              base::StrCat({"No such container: ", name})) ||
          line.ends_with(base::StrCat({"No such object: ", name}))) {
        return true;
      }
    }
    return false;
  }
  const ToolResult listed =
      cli.Run({"list", "--all", "--quiet"}, kInspectTimeout);
  if (!listed.success()) {
    return false;
  }
  for (std::string_view line : base::SplitStringPiece(
           listed.out, "\n", base::TRIM_WHITESPACE,
           base::SPLIT_WANT_NONEMPTY)) {
    if (line == name) {
      return false;
    }
  }
  return true;
}

}  // namespace

base::expected<ContainerStatus, std::string> InspectContainer(
    ContainerCli& cli,
    std::string_view name) {
  return InspectedStatus(
      cli.tool(), name,
      cli.Run(InspectArgs(cli.tool(), name), kInspectTimeout));
}

base::expected<ContainerRecord, std::string> ReadContainerRecord(
    ContainerCli& cli,
    std::string_view name) {
  const ContainerTool tool = cli.tool();
  const ToolResult result = cli.Run(InspectArgs(tool, name), kInspectTimeout);
  const base::expected<ContainerStatus, std::string> status =
      InspectedStatus(tool, name, result);
  if (!status.has_value()) {
    return base::unexpected(status.error());
  }
  if (*status == ContainerStatus::kNotFound) {
    // InspectedStatus reads every failed inspect as NotFound, as the status
    // commands do. The record is refused or acted on, so it tells the two
    // apart: "Install the managed backend" is no answer to a stopped Docker.
    if (!InspectSaysMissing(cli, name, result)) {
      return base::unexpected(
          std::string(kContainerRecordUnreadableError));
    }
    return ContainerRecord();
  }
  if (tool == ContainerTool::kDocker) {
    return ParseDockerRecord(result.out);
  }
  return ParseAppleRecord(name, result.out);
}

namespace {

// Where a published port is bound, as the container's record says.
// kUnknown is a record with no host address (self c1-2050 r1 I1): where
// the runtime's forwarder binds it is not known, so it is neither probed
// on 127.0.0.1 nor taken as exposed.
enum class BindingHost {
  kLoopback,
  kIPv6Loopback,
  kEveryInterface,
  // "::": every IPv6 interface. Docker records it beside "0.0.0.0" for a
  // publish without an address. Exposed, but it never serves a publish on
  // its own (it served none when it was kOther); it only tells an intended
  // LAN publish (network.expose_lan) apart from other exposure.
  kIPv6EveryInterface,
  kUnknown,
  kOther,
};

// `host` is null when the record has no host address field.
BindingHost BindingHostOf(const std::string* host) {
  if (!host || host->empty()) {
    return BindingHost::kUnknown;
  }
  if (*host == "127.0.0.1") {
    return BindingHost::kLoopback;
  }
  if (*host == "::1") {
    return BindingHost::kIPv6Loopback;
  }
  if (*host == "0.0.0.0") {
    return BindingHost::kEveryInterface;
  }
  if (*host == "::") {
    return BindingHost::kIPv6EveryInterface;
  }
  return BindingHost::kOther;
}

// One published port of the container's record.
struct PortBinding {
  uint16_t host_port = 0;
  uint16_t container_port = 0;
  BindingHost host = BindingHost::kOther;
};

std::optional<uint16_t> PortFromInt(int value) {
  if (value < 1 || value > std::numeric_limits<uint16_t>::max()) {
    return std::nullopt;
  }
  return static_cast<uint16_t>(value);
}

std::optional<uint16_t> PortFromText(std::string_view text) {
  int value = 0;
  if (!base::StringToInt(text, &value)) {
    return std::nullopt;
  }
  return PortFromInt(value);
}

bool Serves(const PortBinding& binding, const ContainerPublish& publish) {
  if (binding.host_port != publish.host_port ||
      binding.container_port != publish.container_port) {
    return false;
  }
  // An unknown address serves as every interface did before it was told
  // apart: a record without one still covers the configured ports.
  return publish.address == PublishAddress::kAllInterfaces
             ? binding.host == BindingHost::kEveryInterface ||
                   binding.host == BindingHost::kUnknown
             : binding.host == BindingHost::kLoopback ||
                   binding.host == BindingHost::kEveryInterface ||
                   binding.host == BindingHost::kUnknown;
}

PublishedPorts Cover(base::span<const PortBinding> bindings,
                     base::span<const ContainerPublish> expected) {
  for (const ContainerPublish& publish : expected) {
    if (publish.host_port == 0) {
      continue;
    }
    if (!std::ranges::any_of(bindings, [&publish](const PortBinding& binding) {
          return Serves(binding, publish);
        })) {
      return PublishedPorts::kNotCovered;
    }
  }
  return PublishedPorts::kCovered;
}

// A binding reachable from other machines: explicitly on every interface,
// IPv4 or IPv6, or on an address that is not loopback. An unknown address
// never is.
bool IsExposedBinding(const PortBinding& binding) {
  return binding.host == BindingHost::kEveryInterface ||
         binding.host == BindingHost::kIPv6EveryInterface ||
         binding.host == BindingHost::kOther;
}

// An exposed binding that magician.toml asks for: explicitly on every
// interface, for a publish that is itself on every interface (Magician's
// port under network.expose_lan, ContainerPublishes). A specific LAN
// address is never asked for: the browser publishes without one.
bool IsIntendedExposure(const PortBinding& binding,
                        base::span<const ContainerPublish> expected) {
  if (binding.host != BindingHost::kEveryInterface &&
      binding.host != BindingHost::kIPv6EveryInterface) {
    return false;
  }
  return std::ranges::any_of(
      expected, [&binding](const ContainerPublish& publish) {
        return publish.host_port != 0 &&
               publish.address == PublishAddress::kAllInterfaces &&
               publish.host_port == binding.host_port &&
               publish.container_port == binding.container_port;
      });
}

PublishedPortsRecord RecordOf(base::span<const PortBinding> bindings,
                              base::span<const ContainerPublish> expected) {
  PublishedPortsRecord record;
  record.state = Cover(bindings, expected);
  // Only an explicit address says the port is exposed: an unknown one
  // never does. Exposure magician.toml asks for (network.expose_lan) is
  // lan_shared, never exposed_on_network, so the page never offers to undo
  // the opt-in as if it were a legacy container (C2 review of the
  // setup-split design, C-1).
  record.exposed_on_network =
      std::ranges::any_of(bindings, [expected](const PortBinding& binding) {
        return IsExposedBinding(binding) &&
               !IsIntendedExposure(binding, expected);
      });
  if (record.state != PublishedPorts::kCovered) {
    return record;
  }
  record.lan_shared =
      std::ranges::any_of(bindings, [expected](const PortBinding& binding) {
        return IsIntendedExposure(binding, expected);
      });
  // Probed only when every binding that serves the publish is explicitly
  // on every interface: one on 127.0.0.1 is the forwarder's own, and one
  // with an unknown address may be too. A publish on every interface by
  // the opt-in is probed too: a socket bound to exactly 127.0.0.1 beside
  // it takes the browser's traffic all the same (C2 review, I-5).
  for (const ContainerPublish& publish : expected) {
    if (publish.host_port == 0) {
      continue;
    }
    if (!std::ranges::any_of(bindings, [&publish](const PortBinding& binding) {
          return (binding.host == BindingHost::kLoopback ||
                  binding.host == BindingHost::kUnknown) &&
                 Serves(binding, publish);
        })) {
      record.wildcard_only_ports.push_back(publish.host_port);
    }
  }
  return record;
}

// Docker's {{json .NetworkSettings.Ports}}, or none when it is not a dict.
std::optional<std::vector<PortBinding>> DockerBindings(std::string_view out) {
  const std::optional<base::Value> json =
      base::JSONReader::Read(out, base::JSON_PARSE_RFC);
  if (!json || !json->is_dict()) {
    return std::nullopt;
  }
  std::vector<PortBinding> bindings;
  for (const auto [key, value] : json->GetDict()) {
    // "<container port>/<protocol>".
    const std::string_view spec(key);
    const size_t slash = spec.find('/');
    if (slash == std::string_view::npos || spec.substr(slash + 1) != "tcp") {
      continue;
    }
    const std::optional<uint16_t> container_port =
        PortFromText(spec.substr(0, slash));
    if (!container_port || !value.is_list()) {
      continue;
    }
    for (const base::Value& item : value.GetList()) {
      if (!item.is_dict()) {
        continue;
      }
      const std::string* host_ip = item.GetDict().FindString("HostIp");
      const std::string* host_port = item.GetDict().FindString("HostPort");
      const std::optional<uint16_t> port =
          host_port ? PortFromText(*host_port) : std::nullopt;
      if (!port) {
        continue;
      }
      bindings.push_back({.host_port = *port,
                          .container_port = *container_port,
                          .host = BindingHostOf(host_ip)});
    }
  }
  return bindings;
}

// Apple container's configuration.publishedPorts, or none without it.
std::optional<std::vector<PortBinding>> AppleBindings(std::string_view out) {
  const std::optional<base::Value> json =
      base::JSONReader::Read(out, base::JSON_PARSE_RFC);
  if (!json) {
    return std::nullopt;
  }
  const base::Value* item = &*json;
  if (json->is_list() && !json->GetList().empty()) {
    item = &json->GetList().front();
  }
  if (!item->is_dict()) {
    return std::nullopt;
  }
  const base::DictValue* configuration =
      item->GetDict().FindDict("configuration");
  const base::ListValue* published =
      configuration ? configuration->FindList("publishedPorts") : nullptr;
  if (!published) {
    return std::nullopt;
  }
  std::vector<PortBinding> bindings;
  for (const base::Value& entry : *published) {
    if (!entry.is_dict()) {
      continue;
    }
    const base::DictValue& port = entry.GetDict();
    const std::optional<int> host_port = port.FindInt("hostPort");
    const std::optional<int> container_port = port.FindInt("containerPort");
    const std::string* host = port.FindString("hostAddress");
    const std::string* proto = port.FindString("proto");
    if (!host_port || !container_port || (proto && *proto != "tcp") ||
        !PortFromInt(*host_port) || !PortFromInt(*container_port)) {
      continue;
    }
    bindings.push_back({.host_port = *PortFromInt(*host_port),
                        .container_port = *PortFromInt(*container_port),
                        .host = BindingHostOf(host)});
  }
  return bindings;
}

}  // namespace

PublishedPortsRecord::PublishedPortsRecord() = default;
PublishedPortsRecord::PublishedPortsRecord(const PublishedPortsRecord&) =
    default;
PublishedPortsRecord::PublishedPortsRecord(PublishedPortsRecord&&) = default;
PublishedPortsRecord& PublishedPortsRecord::operator=(
    const PublishedPortsRecord&) = default;
PublishedPortsRecord& PublishedPortsRecord::operator=(PublishedPortsRecord&&) =
    default;
PublishedPortsRecord::~PublishedPortsRecord() = default;

std::vector<std::string> PublishedPortsArgs(ContainerTool tool,
                                            std::string_view name) {
  if (tool == ContainerTool::kDocker) {
    return {"inspect", "--format", "{{json .NetworkSettings.Ports}}",
            std::string(name)};
  }
  return {"inspect", std::string(name)};
}

PublishedPortsRecord ParsePublishedPortsRecord(
    ContainerTool tool,
    std::string_view out,
    base::span<const ContainerPublish> expected,
    std::optional<uint16_t> require_known_address_for) {
  std::optional<std::vector<PortBinding>> bindings =
      tool == ContainerTool::kDocker ? DockerBindings(out) : AppleBindings(out);
  if (!bindings) {
    return PublishedPortsRecord();
  }
  if (require_known_address_for) {
    std::erase_if(*bindings, [port = *require_known_address_for](
                                 const PortBinding& binding) {
      return binding.host_port == port && binding.host == BindingHost::kUnknown;
    });
  }
  return RecordOf(*bindings, expected);
}

PublishedPorts ParseDockerPublishedPorts(
    std::string_view out,
    base::span<const ContainerPublish> expected) {
  return ParsePublishedPortsRecord(ContainerTool::kDocker, out, expected).state;
}

PublishedPorts ParseApplePublishedPorts(
    std::string_view out,
    base::span<const ContainerPublish> expected) {
  return ParsePublishedPortsRecord(ContainerTool::kAppleContainer, out,
                                   expected)
      .state;
}

PublishedPortsRecord ReadPublishedPorts(
    ContainerCli& cli,
    std::string_view name,
    base::span<const ContainerPublish> expected,
    std::optional<uint16_t> require_known_address_for) {
  if (name.empty()) {
    return PublishedPortsRecord();
  }
  const ToolResult result =
      cli.Run(PublishedPortsArgs(cli.tool(), name), kInspectTimeout);
  if (!result.success()) {
    return PublishedPortsRecord();
  }
  return ParsePublishedPortsRecord(cli.tool(), result.out, expected,
                                   require_known_address_for);
}

ManagedContainerStatus ReadManagedContainerStatus(ContainerCli& cli,
                                                  const RuntimeConfig& config,
                                                  PortOps& ports) {
  ManagedContainerStatus read;
  const ContainerTool tool = cli.tool();
  const std::string& name = config.container_name;
  const ToolResult inspect = cli.Run(InspectArgs(tool, name), kInspectTimeout);
  read.status =
      InspectedStatus(tool, name, inspect).value_or(ContainerStatus::kNotFound);
  if (read.status != ContainerStatus::kRunning) {
    return read;
  }
  const std::array<ContainerPublish, 2> publishes = ContainerPublishes(config);
  // Apple container's PublishedPortsArgs is this very inspect: its output
  // is read again instead of a second spawn (self c1-2050 r1 n2).
  const PublishedPortsRecord record =
      tool == ContainerTool::kAppleContainer
          ? ParsePublishedPortsRecord(tool, inspect.out, publishes)
          : ReadPublishedPorts(cli, name, publishes);
  read.exposed_on_network = record.exposed_on_network;
  read.lan_shared = record.lan_shared;
  // The probe CheckRunningContainerPorts runs, in process (self c1-2050 r1
  // m1): only the ports the record serves only on an explicit
  // every-interface address, legacy or the LAN opt-in's (C2 review I-5).
  // Only kHeld is taken: a port the probe cannot check leaves the plain
  // exposed or shared text (C1, 3 Dec 00:05), as get_status only reports
  // and the start refuses it.
  read.loopback_taken =
      (read.exposed_on_network || read.lan_shared) &&
      std::ranges::any_of(record.wildcard_only_ports, [&ports](uint16_t port) {
        return ports.ProbeLoopback(port) == PortProbe::kHeld;
      });
  return read;
}

ContainerStartResult::ContainerStartResult() = default;
ContainerStartResult::ContainerStartResult(ContainerStartResult&&) = default;
ContainerStartResult& ContainerStartResult::operator=(ContainerStartResult&&) =
    default;
ContainerStartResult::~ContainerStartResult() = default;

ContainerStartResult StartContainer(
    ContainerCli& cli,
    const RuntimeConfig& config,
    PortOps& ports,
    base::FunctionRef<ContainerResult()> create) {
  ContainerStartResult start;
  const std::string& name = config.container_name;
  const base::expected<ContainerStatus, std::string> status =
      InspectContainer(cli, name);
  if (!status.has_value()) {
    start.result = base::unexpected(status.error());
    return start;
  }
  switch (*status) {
    case ContainerStatus::kRunning:
      // Running: no start. Its own record must publish the configured ports
      // (self c1-1530 r1 I1): already_running, or a fixed text. Nothing is
      // offered for freeing.
      return CheckRunningContainerPorts(cli, config, ports);
    case ContainerStatus::kStopped:
      start = PreflightPorts(cli, config, ports);
      if (start.result.has_value() && !start.already_running) {
        start.result = RunOnManagedContainer(cli, kStartingTheContainer,
                                             StartExistingArgs(name));
      }
      return start;
    case ContainerStatus::kRestarting:
      start.result =
          base::unexpected(std::string("Container is already restarting"));
      return start;
    case ContainerStatus::kNotFound:
      // A missing container is never created shared on the network: only
      // setup creates one under the LAN gate (C2 swap r1 I-2).
      if (config.expose_lan) {
        start.result =
            base::unexpected(std::string(kSharedContainerMissingError));
        return start;
      }
      // The pre-flight (commands.rs:1751-1802), then rt.start (:1813).
      start = PreflightPorts(cli, config, ports);
      if (start.result.has_value() && !start.already_running) {
        start.result = create();
      }
      return start;
  }
  NOTREACHED();
}

ContainerStartResult PreflightPorts(ContainerCli& cli,
                                    const RuntimeConfig& config,
                                    PortOps& ports) {
  ContainerStartResult start;
  const std::array<ContainerPublish, 2> publishes = ContainerPublishes(config);
  // The in-process probe first (C1 12:25): when every port is free, or
  // frees within the settle, nothing is spawned.
  const std::optional<BlockedPort> blocked = ports.FirstNotFree(publishes);
  if (!blocked) {
    return start;
  }
  // A port the probe cannot check fails closed (C1, 3 Dec 00:05): refused
  // at once with the fixed text. No inspect, no lsof, nothing offered for
  // freeing, and so no `start`, `run` or kill follows.
  if (blocked->probe == PortProbe::kUnknown) {
    start.result = base::unexpected(CantCheckPortError(blocked->port));
    return start;
  }
  // A port is held. It is our own runtime serving only when the managed
  // container itself says so: running by now (started meanwhile, or by its
  // restart policy after a stop), and then its own record decides, as for
  // a container found running. A holder's name never makes it ours (self
  // c1-1530 r1 I1).
  if (!config.container_name.empty()) {
    const base::expected<ContainerStatus, std::string> status =
        InspectContainer(cli, config.container_name);
    if (status.has_value() && *status == ContainerStatus::kRunning) {
      return CheckRunningContainerPorts(cli, config, ports);
    }
  }
  // lsof names every holder, and the kernel each one's executable.
  PortConflicts conflicts = ports.Check(publishes);
  if (conflicts.empty()) {
    // Released between the probe and lsof.
    return start;
  }
  // Refused: nothing is freed without the page's click (D6). The text
  // names the first port not held by a runtime forwarder (else the first)
  // and at most its holder's app name; the pids go to the local log.
  LogPortHolders(conflicts);
  const auto foreign = std::ranges::find_if(
      conflicts,
      [](const PortConflict& conflict) { return !conflict.is_own_container; });
  const PortConflict& named =
      foreign != conflicts.end() ? *foreign : conflicts.front();
  start.result =
      base::unexpected(PortInUseError(named.port, ConflictAppName(named)));
  // Offered for freeing (`port-conflict`, without a pid): only the ports
  // with a holder that is not a container runtime's forwarder. A
  // forwarder may serve this very container or any other of its runtime,
  // so a port only forwarders hold is never offered (Free would not
  // signal them either). With none offered, no `port-conflict` is sent.
  PortConflicts offered;
  for (PortConflict& conflict : conflicts) {
    if (!conflict.is_own_container) {
      offered.push_back(std::move(conflict));
    }
  }
  if (!offered.empty()) {
    start.port_conflict = std::move(offered);
  }
  return start;
}

namespace {

// Whether the managed container's record covers magician.toml's ports as
// loopback publishes: what it would be had network.expose_lan not been
// set. One more read of the record; only on a refusal.
bool CoveredOnLoopbackOnly(ContainerCli& cli, const RuntimeConfig& config) {
  const std::array<ContainerPublish, 2> loopback = ContainerPublishes(
      config.magician_port, config.magicutor_port, /*expose_lan=*/false);
  return ReadPublishedPorts(cli, config.container_name, loopback).state ==
         PublishedPorts::kCovered;
}

}  // namespace

ContainerStartResult CheckRunningContainerPorts(
    ContainerCli& cli,
    const RuntimeConfig& config,
    PortOps& ports,
    bool require_verified_ipv4_api) {
  ContainerStartResult start;
  const std::array<ContainerPublish, 2> publishes = ContainerPublishes(config);
  // Legacy address-less records may still report the runtime as running.
  // They cannot attest where the API is published for password delivery.
  const std::optional<uint16_t> known_api_port =
      require_verified_ipv4_api ? std::make_optional(config.magician_port)
                                : std::nullopt;
  const PublishedPortsRecord record =
      ReadPublishedPorts(cli, config.container_name, publishes, known_api_port);
  switch (record.state) {
    case PublishedPorts::kCovered:
      break;
    case PublishedPorts::kNotCovered:
      // The LAN opt-in saved, but the container still on loopback: its
      // own text, as only a recreate with consent shares it (C2 review C-1,
      // item 6).
      start.result = base::unexpected(
          std::string(config.expose_lan && CoveredOnLoopbackOnly(cli, config)
                          ? kRunningNotSharedYetError
                          : kRunningWithOtherPortsError));
      return start;
    case PublishedPorts::kUnreadable:
      start.result =
          base::unexpected(std::string(kRunningPortsUnreadableError));
      return start;
  }
  // C1, 2 Dec 20:50 (self c1-1530 r2 m2): a loopback publish the record
  // serves only on every interface (a container from before the loopback
  // default) also needs 127.0.0.1:<port> itself free. Another socket bound
  // there exactly would take the browser's traffic.
  std::vector<ContainerPublish> taken;
  for (const ContainerPublish& publish : publishes) {
    if (!std::ranges::contains(record.wildcard_only_ports, publish.host_port)) {
      continue;
    }
    switch (ports.ProbeLoopback(publish.host_port)) {
      case PortProbe::kFree:
        break;
      case PortProbe::kHeld:
        taken.push_back(publish);
        break;
      case PortProbe::kUnknown:
        // Fails closed (C1, 3 Dec 00:05): not "not held". Refused at once
        // with the fixed text; no lsof, and nothing offered for freeing.
        start.result = base::unexpected(CantCheckPortError(publish.host_port));
        return start;
    }
  }
  if (taken.empty()) {
    start.already_running = true;
    start.exposed_on_network = record.exposed_on_network;
    return start;
  }
  // Refused with its own fixed text (self c1-2050 r1 I1): the holder may
  // be our runtime's own forwarder, so no app is named, and the text names
  // the remedy. The pids go to the local log only. Nothing is offered for
  // freeing: our container's forwarder holds the same port, and
  // free_ports signals nothing while the managed container runs.
  const PortConflicts conflicts = ports.Check(taken);
  LogPortHolders(conflicts);
  // A legacy port first: Recreate on this Mac only (loopback) fixes that
  // one. When every taken port is the LAN opt-in's, the text offers no
  // recreate (C2 review I-5).
  const auto legacy =
      std::ranges::find_if(taken, [](const ContainerPublish& publish) {
        return publish.address == PublishAddress::kLoopback;
      });
  start.result = base::unexpected(
      legacy != taken.end()
          ? LoopbackTakenWhileExposedError(legacy->host_port)
          : LoopbackTakenWhileSharedError(taken.front().host_port));
  return start;
}

std::string LoopbackTakenWhileExposedError(uint16_t port) {
  return base::StrCat({"Port ", base::NumberToString(port),
                       " on this Mac is taken while the container is exposed "
                       "on your network. Use Recreate on this Mac only "
                       "(loopback) to fix it."});
}

namespace {

// OwnerReadLoopbackRefusal's text for a record that covers neither form, or
// (`unreadable`) cannot be read: a refusal at every site. Where the share
// recreates the container itself, the restart advice is circular (C2 swap
// r1 I-1), so those sites name C1's way out.
std::string OwnerReadRecordRefusal(OwnerReadSite site, bool unreadable) {
  switch (site) {
    case OwnerReadSite::kRunSetup:
      return unreadable ? kRunningPortsUnreadableError
                        : kRunningWithOtherPortsError;
    case OwnerReadSite::kRecreateLoopback:
    case OwnerReadSite::kRestartWithNewConfig:
    case OwnerReadSite::kContainerUpdate:
      break;
  }
  return unreadable ? kSharedPortsUnreadableError : kSharedWithOtherPortsError;
}

}  // namespace

std::optional<std::string> OwnerReadLoopbackRefusal(ContainerCli& cli,
                                                    const RuntimeConfig& config,
                                                    PortOps& ports,
                                                    OwnerReadSite site) {
  // The record against the config's publishes; a saved opt-in whose
  // recreate did not finish is read against the other form, so a pending
  // share is still checked (Opus r2 minor).
  PublishedPortsRecord record = ReadPublishedPorts(cli, config.container_name,
                                                   ContainerPublishes(config));
  if (record.state == PublishedPorts::kNotCovered) {
    record = ReadPublishedPorts(
        cli, config.container_name,
        ContainerPublishes(config.magician_port, config.magicutor_port,
                           !config.expose_lan));
  }
  switch (record.state) {
    case PublishedPorts::kCovered:
      break;
    case PublishedPorts::kNotCovered:
      return OwnerReadRecordRefusal(site, /*unreadable=*/false);
    case PublishedPorts::kUnreadable:
      return OwnerReadRecordRefusal(site, /*unreadable=*/true);
  }
  if (!std::ranges::contains(record.wildcard_only_ports,
                             config.magician_port)) {
    return std::nullopt;
  }
  switch (ports.ProbeLoopback(config.magician_port)) {
    case PortProbe::kFree:
      return std::nullopt;
    case PortProbe::kHeld:
      return LoopbackTakenWhileSharedError(config.magician_port);
    case PortProbe::kUnknown:
      return CantCheckPortError(config.magician_port);
  }
  return CantCheckPortError(config.magician_port);
}

std::string LoopbackTakenWhileSharedError(uint16_t port) {
  return base::StrCat({"Port ", base::NumberToString(port),
                       " on this Mac is taken by another app while Magican "
                       "is shared on your network."});
}

FreePortsGate FreePortsGateFor(ContainerTool tool,
                               std::string_view name,
                               const ToolResult& inspect) {
  if (!inspect.launched || inspect.timed_out) {
    return FreePortsGate::kUnknown;
  }
  if (inspect.exit_code != 0) {
    // Apple container: no non-zero exit confirms a missing container (self
    // c1-2050 r1 m3). Its `inspect` filters its container list by the ids
    // given and prints the matches, so a missing one is the exit-0 `[]`
    // below (to be confirmed at the checkpoint). A failure is the CLI's or
    // its system service's, and a ContainerizationError's notFound code
    // may be about any object (an image, a kernel, a plugin) without
    // naming ours: kUnknown.
    if (tool != ContainerTool::kDocker) {
      return FreePortsGate::kUnknown;
    }
    const std::string_view line = FirstLine(inspect.err);
    for (std::string_view prefix : kDockerNotFoundPrefixes) {
      if (!name.empty() && line == base::StrCat({prefix, name})) {
        return FreePortsGate::kMayFree;
      }
    }
    return FreePortsGate::kUnknown;
  }
  if (tool == ContainerTool::kDocker) {
    return FreePortsGateForState(tool, DockerStateOf(inspect.out));
  }
  const std::optional<base::Value> json =
      base::JSONReader::Read(inspect.out, base::JSON_PARSE_RFC);
  if (!json) {
    return FreePortsGate::kUnknown;
  }
  const base::Value* item = &*json;
  if (json->is_list()) {
    // `container inspect` lists the containers it found: none is a
    // confirmed not-found.
    if (json->GetList().empty()) {
      return FreePortsGate::kMayFree;
    }
    item = &json->GetList().front();
  }
  const std::string* state = AppleStateOf(*item);
  return state ? FreePortsGateForState(tool, *state) : FreePortsGate::kUnknown;
}

std::string_view FreePortsStateUnknownError(ContainerTool tool) {
  switch (tool) {
    case ContainerTool::kAppleContainer:
      return kFreePortsAppleNotAnsweringError;
    case ContainerTool::kDocker:
      return kFreePortsDockerNotAnsweringError;
  }
  return kFreePortsDockerNotAnsweringError;
}

std::string_view FreePortsNoCliError(ContainerTool tool) {
  switch (tool) {
    case ContainerTool::kAppleContainer:
      return kFreePortsNoAppleContainerError;
    case ContainerTool::kDocker:
      return kFreePortsNoDockerError;
  }
  return kFreePortsNoDockerError;
}

namespace {

// One CLI's free_ports gate on the managed container `name`: nullopt for
// kMayFree, else the refusal's fixed text. Nothing of the output is kept.
std::optional<std::string> FreePortsRefusalFrom(ContainerCli& cli,
                                                std::string_view name) {
  const ToolResult inspect =
      cli.Run(GateInspectArgs(cli.tool(), name), kInspectTimeout);
  switch (FreePortsGateFor(cli.tool(), name, inspect)) {
    case FreePortsGate::kMayFree:
      return std::nullopt;
    case FreePortsGate::kRunning:
      return std::string(kFreePortsWhileRunningError);
    case FreePortsGate::kNotStopped:
      return std::string(kFreePortsNotStoppedError);
    case FreePortsGate::kUnknown:
      return std::string(FreePortsStateUnknownError(cli.tool()));
  }
  NOTREACHED();
}

}  // namespace

base::expected<std::vector<uint16_t>, std::string> FreePortsUnlessContainerRuns(
    const RuntimeFacts& facts,
    ContainerTool tool,
    base::span<ContainerCli* const> clis,
    PortOps& ports,
    base::span<const PortConflict> conflicts) {
  // X3 P2-02 r5: only inspects that confirm the state let Free run, except
  // where no managed container can exist at all.
  if (clis.empty() && facts.placement() != Placement::kContainer) {
    return ports.Free(conflicts);
  }
  if (!facts.config_loads) {
    return base::unexpected(std::string(kFreePortsConfigUnreadableError));
  }
  for (const ContainerCli* cli : clis) {
    CHECK(cli);
  }
  if (facts.placement() == Placement::kContainer &&
      std::ranges::none_of(clis, [tool](const ContainerCli* cli) {
        return cli->tool() == tool;
      })) {
    return base::unexpected(std::string(FreePortsNoCliError(tool)));
  }
  const std::string& name = facts.config.container_name;
  if (base::TrimWhitespaceASCII(name, base::TRIM_ALL).empty()) {
    return base::unexpected(std::string(kFreePortsNoContainerNameError));
  }
  // C1, 3 Dec 03:30 (self x3fix-eacces r1 m5): every CLI that resolves is
  // asked, the detected runtime's first, so a managed container the other
  // runtime still holds (Docker's, after an upgrade to macOS 26 on Apple
  // Silicon) keeps its ports. The first answer that is not kMayFree
  // refuses.
  for (const bool detected : {true, false}) {
    for (ContainerCli* cli : clis) {
      if ((cli->tool() == tool) != detected) {
        continue;
      }
      if (std::optional<std::string> refusal =
              FreePortsRefusalFrom(*cli, name)) {
        return base::unexpected(std::move(*refusal));
      }
    }
  }
  return ports.Free(conflicts);
}

ContainerResult StopContainer(ContainerCli& cli, std::string_view name) {
  return RunOnManagedContainer(cli, "Stopping the container", StopArgs(name));
}

ContainerResult RestartContainer(ContainerCli& cli,
                                 const RuntimeConfig& config,
                                 PortOps& ports) {
  // A port the probe cannot check (C1, 3 Dec 00:05) would fail the
  // pre-flight after the stop: it is refused before anything runs, and the
  // container keeps running. No settle: the container may hold the ports.
  if (const std::optional<uint16_t> unknown =
          ports.FirstUnknown(ContainerPublishes(config))) {
    return base::unexpected(CantCheckPortError(*unknown));
  }
  const std::string& name = config.container_name;
  const base::expected<ContainerStatus, std::string> status =
      InspectContainer(cli, name);
  if (!status.has_value()) {
    return base::unexpected(status.error());
  }
  switch (*status) {
    case ContainerStatus::kRunning: {
      const ContainerResult stopped = StopContainer(cli, name);
      if (!stopped.has_value()) {
        return stopped;
      }
      break;
    }
    case ContainerStatus::kStopped:
      break;
    case ContainerStatus::kRestarting:
    case ContainerStatus::kNotFound:
      return base::unexpected(
          base::StrCat({"Cannot restart existing container '", name,
                        "': ", ContainerStatusName(*status)}));
  }
  // Stopped first, so the container's own binding is gone (or settles
  // within kPortSettleTime) before the probe (C1 12:25). A port another app
  // holds leaves the container stopped. The managed container running
  // again (its restart policy, say) with the configured ports is no
  // conflict: nothing is started.
  ContainerStartResult preflight = PreflightPorts(cli, config, ports);
  if (!preflight.result.has_value() || preflight.already_running) {
    return std::move(preflight.result);
  }
  return RunOnManagedContainer(cli, kStartingTheContainer,
                               StartExistingArgs(name));
}

std::optional<std::string> RecreateLoopbackRefusal(ContainerCli& cli,
                                                   const RuntimeConfig& config,
                                                   bool config_loads) {
  if (!config_loads) {
    return std::string(kRecreateLoopbackConfigError);
  }
  const ContainerTool tool = cli.tool();
  const std::string& name = config.container_name;
  const ToolResult inspect = cli.Run(InspectArgs(tool, name), kInspectTimeout);
  const base::expected<ContainerStatus, std::string> status =
      InspectedStatus(tool, name, inspect);
  if (!status.has_value()) {
    return std::string(kRecreateLoopbackUnreadableError);
  }
  switch (*status) {
    case ContainerStatus::kRunning:
      break;
    case ContainerStatus::kNotFound:
      return std::string(kRecreateLoopbackNoContainerError);
    case ContainerStatus::kStopped:
    case ContainerStatus::kRestarting:
      return std::string(kRecreateLoopbackNotRunningError);
  }
  const std::array<ContainerPublish, 2> publishes = ContainerPublishes(config);
  const PublishedPortsRecord record =
      tool == ContainerTool::kAppleContainer
          ? ParsePublishedPortsRecord(tool, inspect.out, publishes)
          : ReadPublishedPorts(cli, name, publishes);
  if (record.state == PublishedPorts::kUnreadable) {
    return std::string(kRecreateLoopbackUnreadableError);
  }
  if (!record.exposed_on_network) {
    return std::string(kRecreateLoopbackNotExposedError);
  }
  return std::nullopt;
}

namespace {

// Where the managed container's data folder is mounted (MAGICIAN_ROOT_DIR).
constexpr char kDataMountPoint[] = "/data";

// argv after the program for the managed container's mounts. Docker:
// `container inspect`, so no image or volume of that name answers, with a
// template that prints only the mounts. Apple container: its inspect.
std::vector<std::string> DataMountArgs(ContainerTool tool,
                                       std::string_view name) {
  if (tool == ContainerTool::kDocker) {
    return {"container", "inspect", "--format", "{{json .Mounts}}",
            std::string(name)};
  }
  return {"inspect", std::string(name)};
}

// The /data entry of `mounts` against `expected` (resolved, no trailing
// separator). Each entry must be a dict with a string `destination_key`;
// the /data entry also a string `source_key`. `docker`: its "Type" must
// also be "bind" for a match.
DataMountCheck DataMountIn(const base::ListValue& mounts,
                           std::string_view destination_key,
                           std::string_view source_key,
                           bool docker,
                           const base::FilePath& expected) {
  std::optional<DataMountCheck> found;
  for (const base::Value& mount : mounts) {
    if (!mount.is_dict()) {
      return DataMountCheck::kUnknown;
    }
    const base::DictValue& entry = mount.GetDict();
    const std::string* destination = entry.FindString(destination_key);
    if (!destination) {
      return DataMountCheck::kUnknown;
    }
    if (base::FilePath(*destination).StripTrailingSeparators().value() !=
        kDataMountPoint) {
      continue;
    }
    // Mounted more than once: which one the container sees is not known.
    if (found) {
      return DataMountCheck::kUnknown;
    }
    const std::string* source = entry.FindString(source_key);
    if (!source) {
      return DataMountCheck::kUnknown;
    }
    const std::string* type = docker ? entry.FindString("Type") : nullptr;
    const bool bind = !docker || (type && *type == "bind");
    found =
        bind && base::FilePath(*source).StripTrailingSeparators() == expected
            ? DataMountCheck::kMatches
            : DataMountCheck::kDiffers;
  }
  // Read, and nothing is mounted at /data.
  return found.value_or(DataMountCheck::kDiffers);
}

// Docker's {{json .Mounts}}: a list.
DataMountCheck DockerDataMount(std::string_view out,
                               const base::FilePath& expected) {
  const std::optional<base::Value> json =
      base::JSONReader::Read(out, base::JSON_PARSE_RFC);
  if (!json || !json->is_list()) {
    return DataMountCheck::kUnknown;
  }
  return DataMountIn(json->GetList(), "Destination", "Source",
                     /*docker=*/true, expected);
}

// Apple container's inspect: the one array item, or the value itself,
// with configuration.mounts.
DataMountCheck AppleDataMount(std::string_view out,
                              const base::FilePath& expected) {
  const std::optional<base::Value> json =
      base::JSONReader::Read(out, base::JSON_PARSE_RFC);
  if (!json) {
    return DataMountCheck::kUnknown;
  }
  const base::Value* item = &*json;
  if (json->is_list()) {
    if (json->GetList().size() != 1) {
      return DataMountCheck::kUnknown;
    }
    item = &json->GetList().front();
  }
  if (!item->is_dict()) {
    return DataMountCheck::kUnknown;
  }
  const base::DictValue* configuration =
      item->GetDict().FindDict("configuration");
  const base::ListValue* mounts =
      configuration ? configuration->FindList("mounts") : nullptr;
  if (!mounts) {
    return DataMountCheck::kUnknown;
  }
  return DataMountIn(*mounts, "destination", "source", /*docker=*/false,
                     expected);
}

}  // namespace

DataMountCheck ManagedContainerDataMount(ContainerCli& cli,
                                         std::string_view name,
                                         const base::FilePath& expected) {
  if (name.empty() || !expected.IsAbsolute()) {
    return DataMountCheck::kUnknown;
  }
  // As the keyring's provisioning resolves the runtime root it mounts.
  const base::FilePath resolved = base::MakeAbsoluteFilePath(expected);
  if (resolved.empty() || !base::DirectoryExists(resolved)) {
    return DataMountCheck::kUnknown;
  }
  const ContainerTool tool = cli.tool();
  const ToolResult result = cli.Run(DataMountArgs(tool, name), kInspectTimeout);
  if (!result.success()) {
    return DataMountCheck::kUnknown;
  }
  const base::FilePath want = resolved.StripTrailingSeparators();
  return tool == ContainerTool::kDocker ? DockerDataMount(result.out, want)
                                        : AppleDataMount(result.out, want);
}

std::optional<std::string> ShareDataMountRefusal(
    ContainerCli& cli,
    std::string_view name,
    const base::FilePath& expected) {
  switch (ManagedContainerDataMount(cli, name, expected)) {
    case DataMountCheck::kMatches:
      return std::nullopt;
    case DataMountCheck::kDiffers:
      return std::string(kShareDataMountRefusalText);
    case DataMountCheck::kUnknown:
      return std::string(kShareDataMountRefusalText);
  }
  return std::string(kShareDataMountRefusalText);
}

}  // namespace magican::runtime
