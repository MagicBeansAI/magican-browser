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

// What a managed container's own record says of its published ports,
// against `ContainerPublishes` (C1, 2 Dec 15:30: "our own runtime already
// serving", proven by the container itself, never by a process name).
enum class PublishedPorts {
  // Every fixed host port is published to its container port where the
  // publish puts it: a kLoopback publish on 127.0.0.1 or on every
  // interface (both reach the browser's 127.0.0.1), a kAllInterfaces one
  // on every interface. Host port 0 has no fixed port and is skipped.
  kCovered,
  // Read, but some fixed host port is not published so: the configured
  // ports changed since the container was created, say.
  kNotCovered,
  // The CLI failed, or its output does not have the expected shape.
  kUnreadable,
};

// argv after the program for the published ports. Docker: inspect with a
// template that prints only them, as JSON
// ({{json .NetworkSettings.Ports}}, the bindings in effect). Apple
// container has no template: its inspect, of which only
// configuration.publishedPorts is read.
std::vector<std::string> PublishedPortsArgs(ContainerTool tool,
                                            std::string_view name);

// The CLI's output against `expected`. Nothing of `out` is kept, logged or
// returned: Apple's describes the container's environment, which holds
// the API keys.
// Docker: {"3002/tcp": [{"HostIp": "127.0.0.1", "HostPort": "3002"}], ...},
// where null is a port exposed but not published. HostIp "" or "0.0.0.0"
// is every interface.
PublishedPorts ParseDockerPublishedPorts(
    std::string_view out,
    base::span<const ContainerPublish> expected);
// Apple: the first array item, or the value itself, with
// configuration.publishedPorts: [{"hostAddress": "127.0.0.1",
// "hostPort": 3002, "containerPort": 3002, "proto": "tcp"}, ...]. A
// missing hostAddress or proto is every interface, or tcp.
PublishedPorts ParseApplePublishedPorts(
    std::string_view out,
    base::span<const ContainerPublish> expected);

// Runs PublishedPortsArgs on the managed container `name` and parses the
// output in process. kUnreadable for an empty name. Blocking.
PublishedPorts ReadPublishedPorts(ContainerCli& cli,
                                  std::string_view name,
                                  base::span<const ContainerPublish> expected);

using ContainerResult = base::expected<void, std::string>;

struct ContainerStartResult {
  ContainerStartResult();
  ContainerStartResult(ContainerStartResult&&);
  ContainerStartResult& operator=(ContainerStartResult&&);
  ~ContainerStartResult();

  ContainerResult result;
  // Set when Tauri emits `port-conflict` (commands.rs:1778,1792): the whole
  // port check. The page sees it without pids (PortCheckToValue).
  std::optional<PortConflicts> port_conflict;
  // The managed runtime already serves the ports (OwnRuntimeServes), so
  // nothing was started or created: the answer of a running container.
  bool already_running = false;
};

// Whether the holders of the busy ports in `conflicts` are the managed
// runtime already serving (C1, 2 Dec 15:30), which is "already running",
// not a conflict. All of these must hold (fail closed):
// - `name`, the configured container name, is not empty;
// - every busy port has holders, and every holder lsof lists is a
//   container runtime's port forwarder by the kernel's executable path
//   (PortConflict::is_own_container, IsRuntimeForwarder: Docker Desktop's
//   backend, docker-proxy, Colima and Lima's limactl, Apple container's
//   helpers). No process name, argv or substring counts;
// - the managed container `name` is running: `container_running` (the
//   caller's inspect found it so), else a fresh inspect says Running. A
//   forwarder alone proves nothing, as it serves every container of its
//   runtime.
// An unknown holder (lsof named none), a holder of another kind beside a
// forwarder, or a forwarder while the container is not running is not
// ours. The native backend's service is never ours here: this pre-flight
// runs only for the container placement, and a native backend on the
// container's port is a leftover of another placement. Blocking.
bool OwnRuntimeServes(ContainerCli& cli,
                      std::string_view name,
                      base::span<const PortConflict> conflicts,
                      bool container_running);

// start_container_inner's container branch (commands.rs:1724-1818), with
// C1's strict port rule (2 Dec 12:25 and 15:30; X3 r3 I6):
// - running: no `start`. Its ports are checked at once with lsof (no
//   settle): already_running when they are free or OwnRuntimeServes, else
//   refused like any other conflict.
// - stopped: PreflightPorts, then `start`, unless already_running.
// - missing: PreflightPorts, then `create`, which is rt.start (P2-02 slice
//   4b, container_create.h), unless already_running.
// A refusal runs no CLI after the inspect.
ContainerStartResult StartContainer(
    ContainerCli& cli,
    const RuntimeConfig& config,
    PortOps& ports,
    base::FunctionRef<ContainerResult()> create);

// The port pre-flight before every start, restart and create of the
// managed container (commands.rs:1751-1802; C1 12:25 and 15:30). First the
// in-process probe (`ports.FirstInUse`, strict at 127.0.0.1, 0.0.0.0 and
// [::], with the settle): free ports spawn nothing. A port still held gets
// lsof (`ports.Check`), which names every holder:
// - OwnRuntimeServes: already_running, and the caller starts nothing;
// - otherwise refused: PortInUseError's fixed text for the first port not
//   held by a runtime forwarder (else the first), with at most its
//   holder's app name, the whole port check for `port-conflict`, and the
//   pids in the local log only. Unlike Tauri nothing is freed: a `ps`
//   name never proved a holder was the app's, and a forwarder serves
//   other containers too (X3 r3 I6). The page's free_ports, after a
//   click, is the only way to free a port (D6).
// A value without already_running means the ports are clear. Blocking.
ContainerStartResult PreflightPorts(ContainerCli& cli,
                                    const RuntimeConfig& config,
                                    PortOps& ports);

// The same rule for a managed container an inspect just found running,
// before its start is answered as done: lsof at once (it holds its ports,
// so the settle would only wait). Free ports, or OwnRuntimeServes, is
// already_running; any other holder is refused as PreflightPorts refuses
// it. Blocking.
ContainerStartResult CheckRunningContainerPorts(ContainerCli& cli,
                                                const RuntimeConfig& config,
                                                PortOps& ports);

// stop_container_inner's container branch (commands.rs:1832-1843).
ContainerResult StopContainer(ContainerCli& cli, std::string_view name);

// restart_existing (container/mod.rs:440-452) for `config.container_name`,
// with the pre-flight of its start half: a running container is stopped
// first, so its own binding is gone, then PreflightPorts runs before
// `start`. A port another app holds leaves the container stopped; the
// runtime serving again (already_running) answers success without a
// `start`.
ContainerResult RestartContainer(ContainerCli& cli,
                                 const RuntimeConfig& config,
                                 PortOps& ports);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_RUNTIME_H_
