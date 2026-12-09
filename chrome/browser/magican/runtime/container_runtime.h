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

struct RuntimeFacts;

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

// The CLI the free_ports gate asks (C1, 3 Dec 03:30; self x3fix-eacces r1
// m5): ResolveToolProgram's program, else, for Docker only, the first
// executable `docker` in UserDockerBinDirectories(home), the per-user
// folders a GUI app's PATH lacks. Apple container has no per-user folder.
// Empty when nothing is found. Only the gate looks there: every other
// caller keeps Tauri's docker_program(), so start, stop, setup and
// uninstall never run a CLI that Tauri would not have found.
base::FilePath ResolveGateProgram(
    ContainerTool tool,
    const base::FilePath& home,
    const std::optional<std::string>& path_env,
    base::FunctionRef<bool(const base::FilePath&)> is_file,
    base::FunctionRef<bool(const base::FilePath&)> is_executable);
base::FilePath ResolveGateProgram(ContainerTool tool,
                                  const base::FilePath& home);

// argv after the program.
// container_info: docker.rs:309-318, apple.rs:348-352.
std::vector<std::string> InspectArgs(ContainerTool tool, std::string_view name);
// start_existing and stop: docker.rs:57-61,297-301; apple.rs:330-340.
std::vector<std::string> StartExistingArgs(std::string_view name);
std::vector<std::string> StopArgs(std::string_view name);
// tag_image: docker.rs:384-388; apple.rs:408-413, whose system the caller
// starts first.
std::vector<std::string> TagArgs(ContainerTool tool,
                                 std::string_view image,
                                 std::string_view new_tag);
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

// The status text of a running managed container whose record is exposed
// on the network (C1, 2 Dec 20:50; self c1-1530 r2 m2).
inline constexpr char kRunningExposedStatusText[] =
    "running (exposed on your network)";
// The same, when a socket also holds exactly 127.0.0.1 on one of its
// ports, which takes the browser's traffic (self c1-2050 r1 m1).
inline constexpr char kRunningExposedLoopbackTakenStatusText[] =
    "running (exposed on your network, and a port on this Mac is taken)";

// The status text of a running managed container that is shared on the
// network as magician.toml asks (network.expose_lan, P4-setup-split), and
// is exposed no further.
inline constexpr char kRunningSharedStatusText[] =
    "running (shared on your network)";
// The same, when a socket also holds exactly 127.0.0.1 on one of its
// ports.
inline constexpr char kRunningSharedLoopbackTakenStatusText[] =
    "running (shared on your network, and a port on this Mac is taken)";

// What get_status reads of the managed container.
struct ManagedContainerStatus {
  // An inspect error is NotFound, as get_status maps it
  // (commands.rs:212-220).
  ContainerStatus status = ContainerStatus::kNotFound;
  // Running, and its record is exposed_on_network: exposed beyond what
  // magician.toml asks for.
  bool exposed_on_network = false;
  // Running, and its record is lan_shared: Magician's port is on every
  // interface because network.expose_lan asks for it.
  bool lan_shared = false;
  // Running and exposed or shared, and a publish the record serves only on
  // an explicit every-interface address finds 127.0.0.1:<port> itself held
  // (PortOps::ProbeLoopback is kHeld, in process). A probe that cannot
  // tell (kUnknown) leaves it false, so status_text stays the plain
  // exposed text: get_status only reports, and the start's own probe
  // refuses such a port (C1, 3 Dec 00:05).
  bool loopback_taken = false;
};

// get_status's container branch (commands.rs:208-251). `tool` is nullopt
// when Tauri would have no runtime yet (the first run). Beyond Tauri's
// fields: "exposed_on_network", true only for a running container whose
// record is exposed beyond what magician.toml asks for (a container from
// before the loopback default, which setup's recreate_loopback replaces);
// "lan_shared", true only for a running container shared on the network
// as network.expose_lan asks (P4-setup-split), so the page never has to
// infer intent from exposed_on_network; and "status_text":
// kRunningExposedLoopbackTakenStatusText when exposed and 127.0.0.1 is
// also taken, else kRunningExposedStatusText; when only shared,
// kRunningSharedLoopbackTakenStatusText or kRunningSharedStatusText the
// same way; null otherwise.
base::DictValue ContainerStatusFor(std::optional<ContainerTool> tool,
                                   const ManagedContainerStatus& container,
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

// What the managed container's record says of itself, for the image update
// (Tauri's ContainerInfo, container/mod.rs:22-30): what
// check_container_update and perform_container_update read of it
// (updater.rs:79-143).
struct ContainerRecord {
  ContainerStatus status = ContainerStatus::kNotFound;
  // The reference the container was created with: Docker's .Config.Image and
  // Apple Container's configuration.image.reference. Empty when the record
  // has none.
  std::string image;
  // Docker's .Created and Apple Container's configuration.creationDate, as
  // the CLI prints each. Never parsed: the update compares two readings of
  // it (container_update.h). Empty when there is none.
  std::string created_at;
  // Docker's .Image or Apple Container's configuration.image.descriptor.digest.
  std::string image_id;
  // Docker's immutable container ID. Apple's ID is the container name.
  std::string container_id;
  std::string update_label;
};

inline constexpr char kContainerUpdateLabel[] =
    "ai.magicbeans.magican.backend-update";

// A successful `docker inspect --format` (docker.rs:330-355): six `|`
// fields, each trimmed, in order the state, the image reference, the
// creation time, image ID, container ID, and update label.
ContainerRecord ParseDockerRecord(std::string_view out);

// A successful `container inspect` (apple.rs:375-384, 433-470): JSON, the
// first array item or the value itself. The state is read as ParseAppleInspect
// reads it, with its fixed error; then configuration.image.reference (or, as
// Tauri's chain falls back: configuration.image,
// configuration.imageReference, image, Config.Image) and
// configuration.creationDate (or created, createdAt, Created), the image
// descriptor digest and the update label. The environment is never returned.
base::expected<ContainerRecord, std::string> ParseAppleRecord(
    std::string_view name,
    std::string_view out);

// container_info (docker.rs:295-356, apple.rs:344-385) for the container
// `name`: one inspect (InspectArgs) when the container is there. A failed
// inspect is NotFound when it says the container is missing: Docker's on a
// line of its stderr, Apple Container's through its list, asked then and
// only then. Any other failed inspect, a CLI that cannot run, a timeout or
// output that does not parse is an error, the first as
// kContainerRecordUnreadableError. InspectContainer, which the status
// commands read, still answers NotFound for every failed inspect. Blocking.
inline constexpr char kContainerRecordUnreadableError[] =
    "Could not read the backend container's record";
base::expected<ContainerRecord, std::string> ReadContainerRecord(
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
// where null is a port exposed but not published. HostIp "0.0.0.0" is
// every interface; a missing or empty HostIp is an unknown address, which
// serves a publish as every interface would (self c1-2050 r1 I1).
PublishedPorts ParseDockerPublishedPorts(
    std::string_view out,
    base::span<const ContainerPublish> expected);
// Apple: the first array item, or the value itself, with
// configuration.publishedPorts: [{"hostAddress": "127.0.0.1",
// "hostPort": 3002, "containerPort": 3002, "proto": "tcp"}, ...]. A
// missing or empty hostAddress is an unknown address, as for Docker; a
// missing proto is tcp.
PublishedPorts ParseApplePublishedPorts(
    std::string_view out,
    base::span<const ContainerPublish> expected);

// What the container's record says, in full.
struct PublishedPortsRecord {
  PublishedPortsRecord();
  PublishedPortsRecord(const PublishedPortsRecord&);
  PublishedPortsRecord(PublishedPortsRecord&&);
  PublishedPortsRecord& operator=(const PublishedPortsRecord&);
  PublishedPortsRecord& operator=(PublishedPortsRecord&&);
  ~PublishedPortsRecord();

  PublishedPorts state = PublishedPorts::kUnreadable;
  // Some tcp binding of the record can be reached from other machines: its
  // address is explicitly every interface ("0.0.0.0", "::") or one that is
  // not loopback. A container created before the loopback default (C1,
  // 2 Dec 16:40), by Tauri or an earlier build, is. "::1" is not, and
  // neither is a binding with no address: where its forwarder binds is not
  // known (self c1-2050 r1 I1).
  //
  // Exposure magician.toml asks for does not count (P4-setup-split; C2
  // review C-1): a binding explicitly on every interface ("0.0.0.0" or
  // "::") for a publish the config puts on every interface
  // (network.expose_lan) is lan_shared instead. So this stays "exposed
  // beyond what magician.toml asks for", and the page's Recreate on this
  // Mac only (loopback) never undoes the opt-in.
  bool exposed_on_network = false;
  // Only when kCovered: some binding is the exposure magician.toml asks
  // for (above).
  bool lan_shared = false;
  // Only when kCovered: the host ports of the publishes that the record
  // serves only on an explicit every-interface address: never on
  // 127.0.0.1 itself, nor on an unknown address. A socket bound to exactly
  // 127.0.0.1:<port> beside such a binding takes the browser's traffic
  // (self c1-1530 r2 m2), whether the publish is a legacy one or the LAN
  // opt-in's (C2 review I-5).
  std::vector<uint16_t> wildcard_only_ports;
};

// ParseDockerPublishedPorts' or ParseApplePublishedPorts' reading of `out`,
// for `tool`, with the exposure. Unreadable output is a default record.
// When a host port requires a known address, ignore its address-less entries.
PublishedPortsRecord ParsePublishedPortsRecord(
    ContainerTool tool,
    std::string_view out,
    base::span<const ContainerPublish> expected,
    std::optional<uint16_t> require_known_address_for = std::nullopt);

// Runs PublishedPortsArgs on the managed container `name` and parses the
// output in process. kUnreadable for an empty name. Blocking.
PublishedPortsRecord ReadPublishedPorts(
    ContainerCli& cli,
    std::string_view name,
    base::span<const ContainerPublish> expected,
    std::optional<uint16_t> require_known_address_for = std::nullopt);

// get_status's read of the managed container `config.container_name`
// (ContainerStatusFor): one inspect (InspectArgs); for a running container
// its record against ContainerPublishes, and for an exposed one the
// in-process 127.0.0.1 probe of each port CheckRunningContainerPorts would
// probe (self c1-2050 r1 m1). Apple container's record is parsed from that
// same inspect's output, as its PublishedPortsArgs is the same command
// (self c1-2050 r1 n2); Docker's comes from PublishedPortsArgs. Nothing of
// any output is kept. Blocking: never on the UI thread.
ManagedContainerStatus ReadManagedContainerStatus(ContainerCli& cli,
                                                  const RuntimeConfig& config,
                                                  PortOps& ports);

using ContainerResult = base::expected<void, std::string>;

struct ContainerStartResult {
  ContainerStartResult();
  ContainerStartResult(ContainerStartResult&&);
  ContainerStartResult& operator=(ContainerStartResult&&);
  ~ContainerStartResult();

  ContainerResult result;
  // Set when Tauri emits `port-conflict` (commands.rs:1778,1792): the ports
  // of a refusal that are offered for freeing, never one that only a
  // container runtime's forwarder holds (PreflightPorts). The page sees it
  // without pids (PortCheckToValue).
  std::optional<PortConflicts> port_conflict;
  // The managed container is running and its own record publishes the
  // configured ports (CheckRunningContainerPorts), so nothing was started
  // or created: the answer of a running container.
  bool already_running = false;
  // With already_running: the record is exposed on the network
  // (PublishedPortsRecord::exposed_on_network).
  bool exposed_on_network = false;
};

// CheckRunningContainerPorts' refusals: fixed texts, with nothing of the
// CLI's output.
inline constexpr char kRunningWithOtherPortsError[] =
    "The container is running with other ports than the configured ones. "
    "Restart it with the new config to use them.";
inline constexpr char kRunningPortsUnreadableError[] =
    "Could not read which ports the running container publishes. Restart "
    "it with the new config.";
// The managed container is missing while magician.toml still asks to share
// it on the network (a container removed by hand, or an uninstall whose
// clear failed). Start and restart_with_new_config never create it so (C2
// swap r1 I-2); only Run Magician on this Mac does, under its LAN gate.
inline constexpr char kSharedContainerMissingError[] =
    "Magican's container is missing. Install it again with Run Magican on "
    "this Mac; it starts on this Mac only.";

// network.expose_lan asks to share Magician's port on the network, but the
// running container publishes it on this Mac only (C2 review C-1, item 6):
// the opt-in was saved without a recreate. Only setup recreates it, with
// consent; this text says where.
inline constexpr char kRunningNotSharedYetError[] =
    "The container is running on this Mac only, but magician.toml asks to "
    "share it on your network. Use Run Magican on this Mac to recreate "
    "it.";

// CheckRunningContainerPorts' refusal when 127.0.0.1:<port> is held beside
// a record that publishes the port only on an explicit every-interface
// address (self c1-2050 r1 I1): a fixed text with the port, and no app
// name. The holder may be another app, or the runtime's own forwarder
// where the record does not show its real bind (Lima, and Rancher Desktop
// on Lima, forward a guest wildcard to host 127.0.0.1). Either way the
// remedy is setup's recreate_loopback: its new record names 127.0.0.1
// explicitly, so no probe runs on it, and its pre-flight names a real
// holder of the port.
//   "Port <n> on this Mac is taken while the container is exposed on your
//   network. Use Recreate on this Mac only (loopback) to fix it."
std::string LoopbackTakenWhileExposedError(uint16_t port);

// The same refusal when the port is published on every interface because
// network.expose_lan asks for it (C2 review I-5): the remedy is not
// recreate_loopback, which would refuse (nothing beyond the config is
// exposed), so the text offers none.
//   "Port <n> on this Mac is taken by another app while Magician is shared
//   on your network."
std::string LoopbackTakenWhileSharedError(uint16_t port);

// start_container_inner's container branch (commands.rs:1724-1818), with
// C1's strict port rule (2 Dec 12:25 and 15:30; X3 r3 I6; self c1-1530 r1
// I1):
// - running: no `start`. CheckRunningContainerPorts: already_running, or a
//   fixed text; nothing is offered for freeing.
// - stopped: PreflightPorts, then `start`, unless already_running.
// - missing: PreflightPorts, then `create`, which is rt.start (P2-02 slice
//   4b, container_create.h), unless already_running. With
//   network.expose_lan, kSharedContainerMissingError instead.
// A refusal runs no `start` or `create`.
ContainerStartResult StartContainer(
    ContainerCli& cli,
    const RuntimeConfig& config,
    PortOps& ports,
    base::FunctionRef<ContainerResult()> create);

// The port pre-flight before every start, restart and create of the
// managed container (commands.rs:1751-1802; C1 12:25 and 15:30). First the
// in-process probe (`ports.FirstNotFree`, strict at 127.0.0.1, 0.0.0.0 and
// [::], with the settle): free ports spawn nothing. A port it cannot check
// (PortProbe::kUnknown) is refused at once with CantCheckPortError (C1,
// 3 Dec 00:05): no inspect, no lsof, no `port_conflict`. For a port still
// held:
// - a fresh inspect: when the managed container is running by now, its own
//   record decides (CheckRunningContainerPorts), and nothing is offered
//   for freeing. That is the only "our own runtime already serving" (C1, 2 Dec
//   15:30): no process name, path or forwarder ever makes a holder ours
//   (self c1-1530 r1 I1, m1).
// - otherwise lsof (`ports.Check`) names every holder, and the start is
//   refused: PortInUseError's fixed text for the first port not held only
//   by runtime forwarders (else the first), with at most its holder's app
//   name, and the pids in the local log only. `port_conflict` offers only
//   the ports with a holder that is not a runtime forwarder; when there is
//   none, it is not set. Unlike Tauri nothing is freed: a `ps` name never
//   proved a holder was the app's, and a forwarder serves other containers
//   too (X3 r3 I6). The page's free_ports, after a click, is the only way
//   to free a port (D6).
// The native backend's service is never ours here: this pre-flight runs
// only for the container placement. A value without already_running means
// the ports are clear. Blocking.
ContainerStartResult PreflightPorts(ContainerCli& cli,
                                    const RuntimeConfig& config,
                                    PortOps& ports);

// The answer for a managed container an inspect found running (self
// c1-1530 r1 I1, r2 m2): ReadPublishedPorts against ContainerPublishes.
// kNotCovered is kRunningWithOtherPortsError, or kRunningNotSharedYetError
// when network.expose_lan asks for a LAN publish that the record serves on
// loopback only; kUnreadable is kRunningPortsUnreadableError. kCovered is
// already_running, with exposed_on_network from the record, unless a
// publish the record serves only on every interface finds 127.0.0.1:<port>
// itself held (`ports.ProbeLoopback` is kHeld, C1 2 Dec 20:50): then the
// start is refused with LoopbackTakenWhileExposedError, or
// LoopbackTakenWhileSharedError when every such port is the LAN opt-in's
// (lsof runs only so the pids reach the local log). A probe that cannot
// tell (kUnknown) refuses with CantCheckPortError, before any lsof (C1,
// 3 Dec 00:05). A record that binds 127.0.0.1 itself is not probed: its
// own forwarder holds that address. Nor is one with no host address, whose
// forwarder may bind 127.0.0.1 too. None of
// these sets `port_conflict`: nothing is offered for freeing while the
// managed container runs, and our forwarder holds the same port. No
// forwarder name is consulted. Blocking.
ContainerStartResult CheckRunningContainerPorts(
    ContainerCli& cli,
    const RuntimeConfig& config,
    PortOps& ports,
    bool require_verified_ipv4_api = false);

// free_ports' refusals: fixed texts, and nothing was signalled.
inline constexpr char kFreePortsWhileRunningError[] =
    "Nothing was freed: the container is running.";
inline constexpr char kFreePortsNotStoppedError[] =
    "Nothing was freed: the container is not stopped.";
// kUnknown's (self c1-2050 r1 m4): what to do about it, per runtime. Most
// often its daemon or system service is down; whatever the cause, the
// runtime did not say the container is stopped.
inline constexpr char kFreePortsDockerNotAnsweringError[] =
    "Nothing was freed: Docker isn't answering, so Magican can't confirm "
    "its container is stopped. Start Docker or quit the app holding the "
    "port.";
inline constexpr char kFreePortsAppleNotAnsweringError[] =
    "Nothing was freed: Apple Container isn't answering, so Magican can't "
    "confirm its container is stopped. Start Apple Container or quit the "
    "app holding the port.";

// kFreePortsDockerNotAnsweringError or kFreePortsAppleNotAnsweringError.
std::string_view FreePortsStateUnknownError(ContainerTool tool);

// free_ports' refusals before any inspect (X3 P2-02 r5): the managed
// container cannot be named or asked, so nothing proves it stopped.
inline constexpr char kFreePortsConfigUnreadableError[] =
    "Nothing was freed: magician.toml could not be read, so Magican can't "
    "tell which container to check. Fix it, then try again.";
inline constexpr char kFreePortsNoContainerNameError[] =
    "Nothing was freed: magician.toml names no container, so Magican can't "
    "confirm its container is stopped.";
inline constexpr char kFreePortsNoDockerError[] =
    "Nothing was freed: Magican can't find Docker, so it can't confirm its "
    "container is stopped. Quit the app holding the port.";
inline constexpr char kFreePortsNoAppleContainerError[] =
    "Nothing was freed: Magican can't find Apple Container, so it can't "
    "confirm its container is stopped. Quit the app holding the port.";

// kFreePortsNoDockerError or kFreePortsNoAppleContainerError.
std::string_view FreePortsNoCliError(ContainerTool tool);

// What a fresh inspect of the managed container lets free_ports do (C1,
// 2 Dec 20:50; self c1-1530 r2 m1). Stricter than InspectContainer, which
// keeps Tauri's mapping for every other caller (paused is Stopped, and any
// non-zero exit is NotFound).
enum class FreePortsGate {
  // An explicit exited, created or dead state (Apple container's stopped
  // too), or a not-found the CLI confirmed in words this code knows.
  kMayFree,
  // Running or restarting.
  kRunning,
  // An explicit state that is neither: paused, removing or stopping. A
  // paused container's port forward still listens.
  kNotStopped,
  // Anything else: the CLI did not start or timed out, a non-zero exit
  // without a recognised not-found (the daemon is down, say), output that
  // does not parse, or a state not named above.
  kUnknown,
};

// The free_ports gate's inspect (self c1-2050 r1 m2): InspectArgs that
// only a container can answer. Docker: `container inspect`, with the same
// template, so an image, network or volume of the same name never makes
// the answer unreadable. Apple container's `inspect` reads containers
// only, so it is InspectArgs' own. InspectArgs keeps Tauri's untyped argv
// for its other callers (InspectContainer), where such an object makes the
// template fail, which they read as NotFound: the right answer there.
std::vector<std::string> GateInspectArgs(ContainerTool tool,
                                         std::string_view name);

// The gate for `inspect`, the result of GateInspectArgs(tool, name). A
// confirmed not-found is, for Docker, a first stderr line that is exactly
// "Error: No such container: <name>" or "Error response from daemon: No
// such container: <name>" (the newer and the older CLI); for Apple
// container, only an exit-0 reply that is an empty JSON array (its inspect
// lists the containers it found). No Apple non-zero exit confirms a
// missing container: its notFound error code is not tied to our container
// (self c1-2050 r1 m3). Only the gate comes back: nothing of the output is
// kept, logged or returned.
FreePortsGate FreePortsGateFor(ContainerTool tool,
                               std::string_view name,
                               const ToolResult& inspect);

// free_ports (commands.rs:1634-1653) with the managed container `name`
// re-checked right before anything is signalled (self c1-1530 r1 I1, r2
// m1): the page's last port check can be minutes old, and a container
// running or paused now may be what holds the ports. The gate runs in
// every placement, the native one included (self c1-2050 r1 m4): a managed
// container left running after a switch to native still holds its ports.
//
// `clis` is every container CLI that resolves, at most one per tool, each
// non-null; `tool` is DetectContainerTool()'s. RunCommand's free_ports is
// this call, with `facts` as it read them and a CLI for each tool whose
// ResolveGateProgram(tool, facts.home) is not empty (C1, 3 Dec 03:30; self
// x3fix-eacces r1 m5). Before any inspect (X3 P2-02 r5), in this order:
// - The native and external placements with no CLI at all: Free runs.
//   With no container CLI anywhere, no managed container can be running,
//   since only such a CLI can have started one.
// - `facts.config_loads` is false: kFreePortsConfigUnreadableError. The
//   name (and the placement) then come from the defaults, not the file, so
//   the gate could ask about the wrong container.
// - The container placement with no CLI for `tool`:
//   FreePortsNoCliError(tool). The placement says a managed container
//   exists under it, and nothing can ask it.
// - `facts.config.container_name` is empty or only ASCII whitespace:
//   kFreePortsNoContainerNameError. No inspect can name it.
// Then each CLI is asked about the name (GateInspectArgs, FreePortsGateFor),
// `tool`'s first, so a container the other runtime still runs (Docker's,
// after an upgrade to macOS 26 on Apple Silicon) is asked too. The first
// answer that is not kMayFree refuses, and no other CLI runs: kRunning is
// kFreePortsWhileRunningError, kNotStopped kFreePortsNotStoppedError and
// kUnknown FreePortsStateUnknownError(that CLI's tool). Only when every
// CLI answers kMayFree does `ports.Free(conflicts)` run, which keeps its
// own never-kill rules (FreeConflictsWith, MayKill). Nothing is signalled
// on any refusal. Blocking.
base::expected<std::vector<uint16_t>, std::string> FreePortsUnlessContainerRuns(
    const RuntimeFacts& facts,
    ContainerTool tool,
    base::span<ContainerCli* const> clis,
    PortOps& ports,
    base::span<const PortConflict> conflicts);

// stop_container_inner's container branch (commands.rs:1832-1843).
ContainerResult StopContainer(ContainerCli& cli, std::string_view name);

// restart_existing (container/mod.rs:440-452) for `config.container_name`,
// with the pre-flight of its start half: a running container is stopped
// first, so its own binding is gone, then PreflightPorts runs before
// `start`. A port another app holds leaves the container stopped; the
// managed container running again with the configured ports
// (already_running) answers success without a `start`. Before anything
// runs, `ports.FirstUnknown`: a port the probe cannot check is refused with
// CantCheckPortError, and the container keeps running (C1, 3 Dec 00:05).
ContainerResult RestartContainer(ContainerCli& cli,
                                 const RuntimeConfig& config,
                                 PortOps& ports);

// recreate_loopback's refusals (self c1-2050 r1 m5): fixed texts, and
// nothing was stopped, removed or created.
inline constexpr char kRecreateLoopbackConfigError[] =
    "Nothing was recreated: magician.toml could not be read. Fix it, then "
    "try again.";
inline constexpr char kRecreateLoopbackNoContainerError[] =
    "Nothing to recreate: no Magican container was found.";
inline constexpr char kRecreateLoopbackNotRunningError[] =
    "Nothing was recreated: the container is not running. Start it, then "
    "try again.";
inline constexpr char kRecreateLoopbackUnreadableError[] =
    "Nothing was recreated: the container's state could not be read.";
inline constexpr char kRecreateLoopbackNotExposedError[] =
    "Nothing to recreate: the container is not exposed on your network.";

// The share decision that asks OwnerReadLoopbackRefusal. It picks only the
// wording of a record refusal, never whether to refuse.
enum class OwnerReadSite {
  // Run Magician on this Mac: apply_setup_selection and approve_setup
  // (setup_runner.cc LanOptInRefusal).
  kRunSetup,
  // recreate_loopback with the LAN opt-in on.
  kRecreateLoopback,
  // restart_with_new_config that keeps Magician shared.
  kRestartWithNewConfig,
  // perform_update's image update, which recreates the shared container
  // (container_update.h).
  kContainerUpdate,
};

// OwnerReadLoopbackRefusal's record refusals at the sites that recreate the
// shared container themselves (kRecreateLoopback, kRestartWithNewConfig,
// kContainerUpdate). There "Restart it with the new config" names the action
// just refused, so they give C1's way out instead (C2 swap r1 I-1; C1, 3 Dec
// 07:30 and 11:05).
inline constexpr char kSharedWithOtherPortsError[] =
    "The container is running with other ports than the configured ones. "
    "Turn off sharing, recreate Magican, sign in, then share again.";
inline constexpr char kSharedPortsUnreadableError[] =
    "Could not read which ports the running container publishes. Turn off "
    "sharing, recreate Magican, sign in, then share again.";

// Before an owner read that carries the stored engine session to
// 127.0.0.1:<magician_port> (setup_plan.h LanOwnerRefusal): when the
// running record publishes Magician's port only on an explicit
// every-interface address, another socket bound to exactly 127.0.0.1 would
// receive the bearer (C2 re-check N-5). Then the port must probe free on
// 127.0.0.1: kHeld is LoopbackTakenWhileSharedError, kUnknown
// CantCheckPortError. A record that binds 127.0.0.1 itself sends the read
// to our own forwarder: nullopt. The record is read against the config's
// publishes, then, for a pending share or stop, against the other form; a
// record that covers neither, or cannot be read, is refused, so the probe
// is never skipped (Opus r2 minor). At kRunSetup that is
// kRunningWithOtherPortsError or kRunningPortsUnreadableError; at the
// other sites kSharedWithOtherPortsError or kSharedPortsUnreadableError.
// Blocking.
std::optional<std::string> OwnerReadLoopbackRefusal(ContainerCli& cli,
                                                    const RuntimeConfig& config,
                                                    PortOps& ports,
                                                    OwnerReadSite site);

// recreate_loopback's precondition, checked under the lease right before
// the recreate (self c1-2050 r1 m5). The recreate stops and removes the
// managed container and builds it again from magician.toml, so it runs
// only for what get_status offers it for:
// - magician.toml loads (`config_loads`, RuntimeFacts): a file that does
//   not would rebuild the container from every default (image, data
//   folder): kRecreateLoopbackConfigError. No CLI runs.
// - the managed container exists (else kRecreateLoopbackNoContainerError;
//   an inspect that cannot run is kRecreateLoopbackUnreadableError) and
//   runs (else kRecreateLoopbackNotRunningError);
// - its record is exposed on the network beyond what magician.toml asks
//   for (PublishedPortsRecord::exposed_on_network: an explicit
//   every-interface or LAN address that network.expose_lan does not ask
//   for), else kRecreateLoopbackNotExposedError; an unreadable record is
//   kRecreateLoopbackUnreadableError. So a container shared only as the
//   LAN opt-in asks is refused: turning the opt-in off goes through Run
//   Magician on this Mac, with consent (C2 review C-1, item 5). The
//   recreate builds from magician.toml, so with the opt-in on it keeps
//   Magician's port shared and puts only the rest back on loopback.
// A stale page, or a second window after the first already recreated, is
// refused this way. Apple container's record comes from the one inspect,
// as in ReadManagedContainerStatus. nullopt when the recreate may run.
// Blocking.
std::optional<std::string> RecreateLoopbackRefusal(ContainerCli& cli,
                                                   const RuntimeConfig& config,
                                                   bool config_loads);

// What the managed container's own record says of its /data mount, against
// the data folder a setup expects (C1, 3 Dec 06:10).
enum class DataMountCheck {
  // The record mounts exactly `expected`, symlinks resolved, at /data.
  kMatches,
  // The record was read, and its /data is not that folder: another folder,
  // a Docker volume, or no /data mount at all.
  kDiffers,
  // Not known: the CLI failed (no such container, say), its output does not
  // have the expected shape, /data is mounted more than once, or `expected`
  // is not an absolute path to an existing folder.
  kUnknown,
};

// The managed container `name`'s /data mount against `expected`, read in
// process from the runtime's structured inspect output:
// - Docker: `inspect --format {{json .Mounts}}`, [{"Type": "bind",
//   "Source": <host path>, "Destination": "/data", ...}, ...]. Only a bind
//   mount can match.
// - Apple container: `inspect`, the one array item or the value itself,
//   with configuration.mounts: [{"source": <host path>, "destination":
//   "/data", ...}, ...]. The shape is the one the keyring's provisioning
//   already checks before a replace (container_keyring_script.cc,
//   validate_existing). A record without it is kUnknown.
// `expected` is resolved as that provisioning resolves the runtime root
// before it mounts it (Path.resolve(strict=True): symlinks resolved, the
// folder must exist), and the record's source must equal it, trailing
// separators aside. The source itself is not resolved: a symlink may have
// been retargeted since the create. Nothing of the output is kept, logged
// or returned: Apple's describes the container's environment, which holds
// the API keys. Blocking.
DataMountCheck ManagedContainerDataMount(ContainerCli& cli,
                                         std::string_view name,
                                         const base::FilePath& expected);

// ShareDataMountRefusal's one fixed text, for a mismatch and for a mount
// that cannot be checked alike (C1, 3 Dec 07:30). It names the way out that
// works at every share site: recreating would be circular where the refused
// action is the recreate itself.
inline constexpr char kShareDataMountRefusalText[] =
    "Magican's data folder doesn't match the running server. Turn off "
    "sharing, then share again after you sign in.";

// The gate before any share on the network (C1, 3 Dec 06:10): the running
// managed container `name` must mount `expected`, the data folder of the
// configuration being shared (ManagedContainerDataDir), at /data. Else the
// owner read would prove the running server's owner and widen another
// folder's server. kDiffers and kUnknown both give
// kShareDataMountRefusalText: unknown fails closed. nullopt only for
// kMatches. Blocking.
std::optional<std::string> ShareDataMountRefusal(
    ContainerCli& cli,
    std::string_view name,
    const base::FilePath& expected);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_RUNTIME_H_
