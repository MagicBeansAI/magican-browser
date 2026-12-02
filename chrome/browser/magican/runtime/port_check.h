// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_PORT_CHECK_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_PORT_CHECK_H_

#include <stdint.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/runtime_status.h"

namespace magican::runtime {

// Where the container CLI binds a published host port.
enum class PublishAddress {
  // "-p <host>:<container>": every interface. Docker binds 0.0.0.0:<host>,
  // and [::]:<host> where it publishes on IPv6 too.
  kAllInterfaces,
  // "-p 127.0.0.1:<host>:<container>": host loopback only.
  kLoopback,
};

// The ports Magician and Magicutor listen on inside the container
// (container/mod.rs:120-123).
inline constexpr uint16_t kMagicianContainerPort = 3002;
inline constexpr uint16_t kMagicutorContainerPort = 3003;

// One `-p` of the managed container.
struct ContainerPublish {
  friend bool operator==(const ContainerPublish&,
                         const ContainerPublish&) = default;

  uint16_t host_port = 0;
  uint16_t container_port = 0;
  PublishAddress address = PublishAddress::kAllInterfaces;
};

// The managed container's publishes, in order: Magician's port on every
// interface, then Magicutor's on host loopback only (publish_spec,
// docker.rs:727-733; ContainerConfig's ports, container/mod.rs:132-135).
// The one source of ContainerRunArgs' `-p` (PublishSpec) and of the port
// pre-flight, so the probe tests each host port where it will be bound.
std::array<ContainerPublish, 2> ContainerPublishes(uint16_t magician_port,
                                                   uint16_t magicutor_port);

// PortConflict (port_check.rs:12-20). The page sees it as JSON.
struct PortConflict {
  PortConflict();
  PortConflict(uint16_t port,
               std::optional<uint32_t> pid,
               std::optional<std::string> process_name,
               bool is_own_container);
  PortConflict(const PortConflict&);
  PortConflict(PortConflict&&);
  PortConflict& operator=(const PortConflict&);
  PortConflict& operator=(PortConflict&&);
  ~PortConflict();

  uint16_t port = 0;
  std::optional<uint32_t> pid;
  std::optional<std::string> process_name;
  // The holder looks like the app's own container (stale or zombie).
  bool is_own_container = false;
};

using PortConflicts = std::vector<PortConflict>;

// ContainerConfig's host ports (container/mod.rs:132-135): Magician's,
// then Magicutor's.
std::vector<uint16_t> ContainerHostPorts(const RuntimeConfig& config);

// Absolute tools; Tauri finds `lsof`, `ps` and `kill` on PATH.
inline constexpr char kLsofPath[] = "/usr/sbin/lsof";
inline constexpr char kPsPath[] = "/bin/ps";
inline constexpr char kKillPath[] = "/bin/kill";

// argv after the program (port_check.rs:86-87,106-107,124-136).
std::vector<std::string> LsofArgs(uint16_t port);
std::vector<std::string> PsArgs(uint32_t pid);
std::vector<std::string> KillArgs(uint32_t pid, bool force);

// identify_port_holder_unix: the first stdout line, trimmed, as a u32.
std::optional<uint32_t> ParseLsofPid(std::string_view out);

// Whether `pid` is one of the lines of `lsof -t` output.
bool LsofListsPid(std::string_view out, uint32_t pid);

// get_process_name: stdout trimmed, when not empty.
std::optional<std::string> ParseProcessName(std::string_view out);

// check_ports' is_own test (port_check.rs:42-50). Unlike Tauri, an empty
// `container_name` matches nothing, so it never makes every holder "own".
bool IsOwnHolder(const std::optional<std::string>& process_name,
                 std::string_view container_name);

// Not in Tauri: never signal pid 0 or 1, this process, or a value that is not
// a pid. lsof only reports real pids; this is a guard on the kill path.
bool MayKill(uint32_t pid, uint32_t self);

// check_ports (port_check.rs:36-67) over injected probes. `available` binds
// 127.0.0.1:<port>; `holder` asks lsof and ps.
using PortHolder = std::pair<uint32_t, std::optional<std::string>>;
PortConflicts CheckPortsWith(
    base::span<const uint16_t> ports,
    std::string_view container_name,
    base::FunctionRef<bool(uint16_t)> available,
    base::FunctionRef<std::optional<PortHolder>(uint16_t)> holder);

// free_conflicted_ports (port_check.rs:153-181) over injected probes: the
// ports still held. `kill` is kill_port_holder. Unlike Tauri:
// - `holds` asks lsof again whether the pid still listens on the port, just
//   before `kill`. A pid that no longer does is not signalled, and its port
//   is only rechecked: the conflicts can be minutes old, and their pid may
//   have exited and been reused (self r1 m2).
// - A pid that holds two ports is signalled once; its second port is only
//   rechecked.
std::vector<uint16_t> FreeConflictsWith(
    base::span<const PortConflict> conflicts,
    base::FunctionRef<bool(uint16_t, uint32_t)> holds,
    base::FunctionRef<bool(uint32_t)> kill,
    base::FunctionRef<bool(uint16_t)> available);

// PortCheckResult as JSON: {"conflicts": [PortConflict...]}.
base::DictValue PortCheckToValue(base::span<const PortConflict> conflicts);
base::ListValue PortsToValue(base::span<const uint16_t> ports);

// free_ports' `pids` argument: exactly {"pids": [u32...]}, at most 64.
std::optional<std::vector<uint32_t>> ParseFreePortsArgs(
    const base::Value* args);

// D6 = B: the conflicts in this page's last port check whose pid the page
// asked for. Every other pid is dropped, so it is never signalled.
PortConflicts ConflictsForPids(base::span<const uint32_t> pids,
                               base::span<const PortConflict> last_check);

// start_container_inner's error when the app's own stale holders could not
// be freed (commands.rs:1766-1776). Its foreign-holder error, which named
// the other app and its pid, is PortInUseError's fixed text here (C1 12:25).
std::string StillBlockedError(base::span<const uint16_t> ports);

// The port pre-flight before a start or create of the managed container
// (C1, 2 Dec 12:25): the answer when a host port is already bound on
// 127.0.0.1 by something else. Fixed text; no docker or container output.
//   "Port <n> is already in use by another app"
std::string PortInUseError(uint16_t port);

// A port found in use is probed again every kPortSettleInterval, for up to
// kPortSettleTime in all, before it counts: a port the managed container
// held a moment ago (stopped or removed just before, or Colima's port
// forward, which follows the VM's listeners a few seconds late) is not
// taken for another app's.
inline constexpr base::TimeDelta kPortSettleTime = base::Seconds(5);
inline constexpr base::TimeDelta kPortSettleInterval = base::Milliseconds(250);

// The pre-flight's probe over injected probes: the first of `ports` that
// `in_use` still reports after the settle, or none. Port 0 is skipped (no
// fixed port to hold). `wait` sleeps; the settle budget is shared by all
// ports, so a call waits at most kPortSettleTime.
std::optional<uint16_t> FirstPortInUseWith(
    base::span<const uint16_t> ports,
    base::FunctionRef<bool(uint16_t)> in_use,
    base::FunctionRef<void(base::TimeDelta)> wait);

// The real probes. Blocking; needs MayBlock and base sync primitives.
class PortOps {
 public:
  virtual ~PortOps() = default;
  virtual PortConflicts Check(base::span<const uint16_t> ports,
                              std::string_view container_name) = 0;
  virtual std::vector<uint16_t> Free(
      base::span<const PortConflict> conflicts) = 0;
  // FirstPortInUseWith over IsLocalPortInUse. In process: no child.
  virtual std::optional<uint16_t> FirstInUse(
      base::span<const uint16_t> ports) = 0;
};

class SystemPortOps : public PortOps {
 public:
  PortConflicts Check(base::span<const uint16_t> ports,
                      std::string_view container_name) override;
  std::vector<uint16_t> Free(base::span<const PortConflict> conflicts) override;
  std::optional<uint16_t> FirstInUse(base::span<const uint16_t> ports) override;
};

// is_port_available: binds 127.0.0.1:<port> as std's TcpListener does
// (SO_REUSEADDR, then listen).
bool IsPortAvailable(uint16_t port);

// The same bind test, true only when it fails with EADDRINUSE: something
// holds 127.0.0.1:<port>, where the container publishes it. Any other
// failure (no socket, say) is not "in use", so a start is never refused
// for another app that is not there; the CLI then answers as before.
// Non-blocking calls only (socket, bind, listen, close).
bool IsLocalPortInUse(uint16_t port);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_PORT_CHECK_H_
