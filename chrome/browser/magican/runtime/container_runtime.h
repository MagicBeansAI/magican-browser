// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_RUNTIME_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_RUNTIME_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/port_check.h"
#include "chrome/browser/magican/runtime/runtime_status.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

namespace magican::runtime {

// DetectedRuntime (container/detect.rs:9-15).
enum class ContainerTool { kAppleContainer, kDocker };

// ContainerStatus (container/mod.rs:30-36).
enum class ContainerStatus { kRunning, kStopped, kRestarting, kNotFound };

// detect_runtime() on macOS (detect.rs:22-51): Apple Container on Apple
// Silicon with macOS 26 or later, whether or not its CLI is installed yet;
// Docker otherwise, whether or not its daemon runs. It never fails on macOS.
ContainerTool DetectContainerTool(bool arm64, int macos_major);
ContainerTool DetectContainerTool();

// name() (apple.rs:161-163, docker.rs:63-65).
std::string_view ContainerToolName(ContainerTool tool);

// The CLI's own name, as Tauri's error texts show it.
std::string_view ContainerToolCommand(ContainerTool tool);

// docker_program() (docker.rs:426-472) and find_container_cli_path()
// (apple.rs:410-416): the fixed install paths that are files, then the first
// executable file of that name on PATH. Tauri also searches a relative PATH
// entry; this searches absolute ones only. Empty when nothing is found.
base::FilePath ResolveToolProgram(
    ContainerTool tool,
    const std::optional<std::string>& path_env,
    base::FunctionRef<bool(const base::FilePath&)> is_file,
    base::FunctionRef<bool(const base::FilePath&)> is_executable);
base::FilePath ResolveToolProgram(ContainerTool tool);

// argv after the program.
// container_info: docker.rs:309-318, apple.rs:348-352.
std::vector<std::string> InspectArgs(ContainerTool tool, std::string_view name);
// start_existing and stop: docker.rs:57-61,297-301; apple.rs:330-340.
std::vector<std::string> StartExistingArgs(std::string_view name);
std::vector<std::string> StopArgs(std::string_view name);
// host_relay_command + session (container_host_relay.rs:109-117).
std::vector<std::string> HostRelayArgs(std::string_view name,
                                       std::string_view worker);

// A successful `docker inspect --format` (docker.rs:330-340): the first `|`
// field picks the state, and anything unknown is Stopped.
ContainerStatus ParseDockerInspect(std::string_view out);

// A successful `container inspect` (apple.rs:363-375,423-440): JSON, the
// first array item or the value itself, then the first status path that is
// a string. An unknown state is an error, never Stopped, with a fixed text
// ("Unknown Apple Container state for <name>"): nothing of the output is in
// any error, as the container's environment holds the API keys (X3 I1).
base::expected<ContainerStatus, std::string> ParseAppleInspect(
    std::string_view name,
    std::string_view out);

// format!("{:?}", status).
std::string_view ContainerStatusName(ContainerStatus status);

// get_status's container branch (commands.rs:208-251). `tool` is nullopt
// when Tauri would have no runtime yet (the first run).
base::DictValue ContainerStatusFor(std::optional<ContainerTool> tool,
                                   ContainerStatus status,
                                   const RuntimeConfig& config);

// Runs one container CLI command. Blocking.
class ContainerCli {
 public:
  virtual ~ContainerCli() = default;
  virtual ContainerTool tool() const = 0;
  virtual ToolResult Run(const std::vector<std::string>& args,
                         base::TimeDelta timeout) = 0;
};

// The real CLI at an absolute `program` (empty: not installed).
class SystemContainerCli : public ContainerCli {
 public:
  SystemContainerCli(ContainerTool tool, base::FilePath program);
  ~SystemContainerCli() override;

  ContainerTool tool() const override;
  ToolResult Run(const std::vector<std::string>& args,
                 base::TimeDelta timeout) override;

 private:
  const ContainerTool tool_;
  const base::FilePath program_;
};

// How long the watchdog lets an inspect, and any other command, run.
inline constexpr base::TimeDelta kInspectTimeout = base::Seconds(30);
inline constexpr base::TimeDelta kContainerCommandTimeout = base::Seconds(120);

// The CLI wrappers' error (apple.rs:28-46, docker.rs:26-45) with only the
// first stderr line: "`docker pull <image>` failed (exit 1): <line>".
// Never for a step on the managed container: KeyedContainerFailure.
std::string ToolCommandFailure(ContainerTool tool,
                               const std::vector<std::string>& args,
                               const ToolResult& result,
                               base::TimeDelta timeout);

// The error of a container CLI step that may have seen the API keys (X1 r2
// I1, self x1r2 m1): `run` with the env-file, and every start, stop and
// removal of the managed container, whose environment holds the keys of its
// create. Fixed text with the operation and how it ended:
//   "<operation> failed (exit N)"
//   "<operation> failed: timed out after N seconds"
//   "<operation> failed: the container CLI could not be started"
// No byte of the child's stdout or stderr is in it, so no truncated,
// wrapped or reformatted key can reach the page, a Setup event or a log.
// Steps that run before the env-file exists and never touch that container
// (Apple Container's system and DNS, the runtime install, the image pull)
// keep the first stderr line (ToolCommandFailure).
std::string KeyedContainerFailure(std::string_view operation,
                                  const ToolResult& result,
                                  base::TimeDelta timeout);

// container_info (docker.rs:309-350, apple.rs:348-375). A failed inspect is
// NotFound; a CLI that cannot run, or unknown output, is an error. The port
// list Tauri also reads is not: nothing here uses it.
base::expected<ContainerStatus, std::string> InspectContainer(
    ContainerCli& cli,
    std::string_view name);

using ContainerResult = base::expected<void, std::string>;

struct ContainerStartResult {
  ContainerStartResult();
  ContainerStartResult(ContainerStartResult&&);
  ContainerStartResult& operator=(ContainerStartResult&&);
  ~ContainerStartResult();

  ContainerResult result;
  // Set when Tauri emits `port-conflict` (commands.rs:1778,1792): the whole
  // port check.
  std::optional<PortConflicts> port_conflict;
};

// start_container_inner's container branch (commands.rs:1724-1818). A
// running container is left as it is: its own binding of the host ports is
// no conflict, and nothing is probed. A stopped one is started only after
// PreflightHostPorts. A missing container gets the port pre-flight
// (PreflightContainerPorts), then `create`, which is rt.start (P2-02 slice
// 4b, container_create.h). A port still blocked, or held by anything else,
// stops it before `start` or `create`: no CLI runs.
ContainerStartResult StartContainer(
    ContainerCli& cli,
    const RuntimeConfig& config,
    PortOps& ports,
    base::FunctionRef<ContainerResult()> create);

// The port pre-flight before `start` of the existing managed container
// (C1, 2 Dec 12:25), which must not be running: `ports.FirstInUse` on the
// configured host ports, each where it is published (ContainerPublishes),
// in process, with the settle. A port still held is PortInUseError's fixed
// text. Blocking.
ContainerResult PreflightHostPorts(const RuntimeConfig& config, PortOps& ports);

// start_container_inner's pre-flight for a missing container
// (commands.rs:1751-1802), run before every create. First the in-process
// probe (`ports.FirstInUse`, with the settle): free ports spawn nothing. A
// port still held gets Tauri's check, so the app's own stale holders (a
// leftover docker-proxy, say) are freed; a port still blocked after that is
// StillBlockedError, and one held by anything else is PortInUseError's
// fixed text (C1 12:25). Both carry the whole port check for
// `port-conflict`. Its value means the ports are clear. Blocking.
ContainerStartResult PreflightContainerPorts(const RuntimeConfig& config,
                                             PortOps& ports);

// stop_container_inner's container branch (commands.rs:1832-1843).
ContainerResult StopContainer(ContainerCli& cli, std::string_view name);

// restart_existing (container/mod.rs:440-452) for `config.container_name`,
// with the pre-flight of its start half: a running container is stopped
// first, so its own binding is gone, then PreflightHostPorts runs before
// `start`. A port another app holds leaves the container stopped.
ContainerResult RestartContainer(ContainerCli& cli,
                                 const RuntimeConfig& config,
                                 PortOps& ports);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_RUNTIME_H_
