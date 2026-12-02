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
#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/magican/runtime/runtime_status.h"

namespace magican::runtime {

// Where the container CLI binds a published host port.
enum class PublishAddress {
  // "-p <host>:<container>": every interface. Docker binds 0.0.0.0:<host>,
  // and [::]:<host> where it publishes on IPv6 too. LAN exposure: only
  // Magician's port, and only by the explicit opt-in network.expose_lan
  // (C1, 2 Dec 16:40; P4-setup-split).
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
  PublishAddress address = PublishAddress::kLoopback;
};

// The managed container's publishes, in order: Magician's port, then
// Magicutor's, both on host loopback only (C1, 2 Dec 16:40: loopback by
// default, LAN an explicit opt-in). With `expose_lan`, Magician's port is
// published on every interface; Magicutor's always stays on loopback
// (P4-setup-split). Tauri published Magician's on every interface
// (publish_spec, docker.rs:727-733; ContainerConfig's ports,
// container/mod.rs:132-135).
// The one source of ContainerRunArgs' `-p` (PublishSpec) and of the port
// pre-flight, so the probe tests each host port where it will be bound.
std::array<ContainerPublish, 2> ContainerPublishes(uint16_t magician_port,
                                                   uint16_t magicutor_port,
                                                   bool expose_lan);
// The same from magician.toml: its two ports and network.expose_lan. Every
// caller that has the config uses this one, so none can leave the opt-in
// out (C2 review of the setup-split design, C-1).
std::array<ContainerPublish, 2> ContainerPublishes(const RuntimeConfig& config);

// One process listening on a port: a pid lsof lists, and what the kernel
// says of it. Browser-side only: the page sees at most `app_name`, and
// only the pid reaches the local log (C1, 2 Dec 15:30).
struct PortHolder {
  PortHolder();
  explicit PortHolder(uint32_t pid);
  PortHolder(const PortHolder&);
  PortHolder(PortHolder&&);
  PortHolder& operator=(const PortHolder&);
  PortHolder& operator=(PortHolder&&);
  ~PortHolder();

  uint32_t pid = 0;
  // The holder's executable as the kernel records it (proc_pidpath), not
  // its argv[0] or `ps` name, which a process sets itself. Empty when
  // unknown.
  base::FilePath executable;
  // AppNameForExecutable(executable).
  std::optional<std::string> app_name;
};

// PortConflict (port_check.rs:12-20). The page sees it as JSON, without
// any pid or executable (PortCheckToValue).
struct PortConflict {
  PortConflict();
  PortConflict(uint16_t port, std::vector<PortHolder> holders);
  PortConflict(const PortConflict&);
  PortConflict(PortConflict&&);
  PortConflict& operator=(const PortConflict&);
  PortConflict& operator=(PortConflict&&);
  ~PortConflict();

  uint16_t port = 0;
  // Every process lsof lists as listening on `port`, in its order. Empty
  // when lsof named none (another user's socket, say): the holder is then
  // unverified.
  std::vector<PortHolder> holders;
  // Every holder is some container runtime's port forwarder by executable
  // name (IsRuntimeForwarder); false when there is none. Tauri's JSON name,
  // but it never means "ours": a forwarder serves every container of its
  // runtime, and a list of names can miss one. It is no reason to say a
  // container is running (that comes only from the managed container's
  // own record, container_runtime.h), only a reason not to offer killing:
  // PreflightPorts leaves such a port out of `port-conflict`, and Free
  // never signals a forwarder. The page must not read it as "ours" (self
  // c1-1530 r1 nit).
  bool is_own_container = false;
  // Where `port` is published, so Free rechecks it where Check probed it.
  // Not in the JSON.
  PublishAddress address = PublishAddress::kAllInterfaces;
};

using PortConflicts = std::vector<PortConflict>;

// Absolute tools; Tauri finds `lsof` and `kill` on PATH. `ps` is no
// longer run: the kernel names the executable (PortHolder).
inline constexpr char kLsofPath[] = "/usr/sbin/lsof";
inline constexpr char kKillPath[] = "/bin/kill";

// argv after the program (port_check.rs:86-87,124-136).
std::vector<std::string> LsofArgs(uint16_t port);
std::vector<std::string> KillArgs(uint32_t pid, bool force);

// Every pid of `lsof -t` output, one per line, in order and once each.
// Unlike identify_port_holder_unix, which read only the first line, every
// listener counts (X3 r3 I6): a port is ours only when all of them are.
std::vector<uint32_t> ParseLsofPids(std::string_view out);

// Whether `pid` is one of the lines of `lsof -t` output.
bool LsofListsPid(std::string_view out, uint32_t pid);

// Whether `executable` is a container runtime's host port forwarder, by the
// kernel's executable path (never a name a process gives itself): Docker
// Desktop's com.docker.backend (and com.docker.vpnkit, vpnkit-bridge of
// older releases), docker-proxy, Colima and Lima's limactl host agent, and
// Apple container's container-runtime-linux and container-apiserver, or a
// file whose name starts with com.apple.container (Tauri's own-holder
// names, port_check.rs:42-50). False for an empty path. A forwarder is not
// by itself the managed container's: another container's ports go through
// the same process.
bool IsRuntimeForwarder(const base::FilePath& executable);

// The outermost `.app` bundle `executable` lies inside (an `.app`
// component, ASCII case-insensitive, that is not the last one); empty when
// none. Outermost, not innermost: it is the app the user installed, sees
// in the Dock and can quit (Docker, not com.docker.backend; Visual Studio
// Code, not "Code Helper (Plugin)"); inner bundles are helpers named after
// how the app is built.
base::FilePath OutermostAppBundle(const base::FilePath& executable);

// A bundle name fit for the page, or none (C1 15:30): valid UTF-8; control,
// zero-width, bidirectional formatting and other invisible characters
// dropped (soft hyphen, combining grapheme joiner, Hangul fillers,
// Mongolian vowel separator, variation selectors, interlinear annotation
// and tag characters; self c1-1530 r1 nit); whitespace trimmed; at most
// kMaxAppNameLength UTF-16 units, never splitting a surrogate pair; none
// when it holds a '/' (no path) or nothing is left.
inline constexpr size_t kMaxAppNameLength = 64;
std::optional<std::string> SanitizeAppName(std::string_view name);

// The folders whose apps may be named (self c1-1530 r1 m2):
// /Applications, /System/Applications and <home>/Applications (not for an
// empty or relative home). Reading a bundle anywhere else (~/Desktop,
// ~/Documents, ~/Downloads, a removable or network volume) could raise a
// privacy prompt or block on a dead mount, so such an app gets no name
// ("another app").
std::vector<base::FilePath> AppNameRoots(const base::FilePath& home);

// The largest Info.plist read for a name.
inline constexpr size_t kMaxInfoPlistBytes = 1024 * 1024;

// The app name of the process whose executable is `executable`, when its
// outermost bundle lies strictly under one of `app_roots` (the path holds
// no ".."): that bundle's Contents/Info.plist CFBundleDisplayName, else
// its CFBundleName, else the bundle folder's name without ".app",
// whichever first passes SanitizeAppName. Info.plist is read only when
// lstat finds a regular file of at most kMaxInfoPlistBytes; it is opened
// with O_NOFOLLOW and O_NONBLOCK and must still be that file (st_dev,
// st_ino, size) before it is read, so a link, a FIFO or a device is never
// opened for reading. Parsed in process (CoreFoundation), nothing spawned.
// None when the executable is in no bundle or the bundle is under no root.
// Blocking: never on the UI thread (ScopedBlockingCall).
std::optional<std::string> AppNameForExecutable(
    const base::FilePath& executable,
    base::span<const base::FilePath> app_roots);
// Over AppNameRoots(HomeDirectory()).
std::optional<std::string> AppNameForExecutable(
    const base::FilePath& executable);

// Not in Tauri: never signal pid 0 or 1, this process, or a value that is not
// a pid. lsof only reports real pids; this is a guard on the kill path.
bool MayKill(uint32_t pid, uint32_t self);

// check_ports (port_check.rs:36-67) over injected probes, for each host
// port of `publishes`. `available` is IsPortAvailable; `holders` asks lsof
// and the kernel. Each conflict keeps the address and is_own_container is
// set from its holders.
PortConflicts CheckPortsWith(
    base::span<const ContainerPublish> publishes,
    base::FunctionRef<bool(uint16_t, PublishAddress)> available,
    base::FunctionRef<std::vector<PortHolder>(uint16_t)> holders);

// free_conflicted_ports (port_check.rs:153-181) over injected probes: the
// ports still held, each once. `kill` is kill_port_holder. Unlike Tauri:
// - `holds` asks lsof again whether the pid still listens on the port, just
//   before `kill`. A pid that no longer does is not signalled, and its port
//   is only rechecked: the conflicts can be minutes old, and their pid may
//   have exited and been reused (self r1 m2).
// - A pid that holds two ports is signalled once; its second port is only
//   rechecked.
// - A container runtime's forwarder (IsRuntimeForwarder) is never
//   signalled: it serves every container of that runtime, Docker Desktop
//   itself included. Its port stays blocked.
// - A conflict with no holder named is still blocked: nothing to signal.
// The recheck is `available` at the conflict's address.
std::vector<uint16_t> FreeConflictsWith(
    base::span<const PortConflict> conflicts,
    base::FunctionRef<bool(uint16_t, uint32_t)> holds,
    base::FunctionRef<bool(uint32_t)> kill,
    base::FunctionRef<bool(uint16_t, PublishAddress)> available);

// PortCheckResult as the page sees it (C1, 2 Dec 15:30; X3 r3 I7):
// {"conflicts": [{"port": n, "app_name": "<App>" | null,
// "is_own_container": bool}...]}. No pid, process name or path: the
// `port-conflict` event and check_ports' answer both use this.
// is_own_container: only forwarders hold the port, never "ours"
// (PortConflict::is_own_container). A `port-conflict` event no longer
// holds such a port; check_ports' answer still may.
base::DictValue PortCheckToValue(base::span<const PortConflict> conflicts);
base::ListValue PortsToValue(base::span<const uint16_t> ports);

// free_ports' argument (C1, 2 Dec 15:30): exactly {"ports": [port...]},
// each 1-65535, at most 64. Tauri's {"pids": [...]} is gone: the page no
// longer sees a pid, so it asks for "the holders of port <n> from the last
// check" and the browser keeps the pids.
std::optional<std::vector<uint16_t>> ParseFreePortsArgs(
    const base::Value* args);

// D6 = B, by port: the conflicts in this page's last port check on a port
// the page asked for. A port the last check did not report is dropped, so
// no holder of it is signalled; a conflict whose holder lsof did not name
// is kept, and Free answers its port as still blocked.
PortConflicts ConflictsForPorts(base::span<const uint16_t> ports,
                                base::span<const PortConflict> last_check);

// The port pre-flight's refusal before a start, restart or create of the
// managed container (C1, 2 Dec 12:25 and 15:30): fixed text with the port
// and at most the holder's app name (PortHolder::app_name); never a pid,
// command line, path or docker output.
//   "Port <n> is in use by <App>"
//   "Port <n> is already in use by another app"
std::string PortInUseError(uint16_t port,
                           const std::optional<std::string>& app_name);

// The refusal when a bind probe could not check a port (PortProbe::kUnknown;
// C1, 3 Dec 00:05): fixed text with the port only. Nothing is offered for
// freeing, and nothing names a holder.
//   "Can't check port <n>"
std::string CantCheckPortError(uint16_t port);

// The app name a refusal of `conflict` shows: that of its first holder
// that is not a runtime forwarder (the other app beside one), else of its
// first holder; none without holders.
std::optional<std::string> ConflictAppName(const PortConflict& conflict);

// What a bind probe found at a port (C1, 3 Dec 00:05: fail closed).
enum class PortProbe {
  // Every bind worked.
  kFree,
  // A bind failed with EADDRINUSE: a socket holds the port.
  kHeld,
  // A bind, socket or setsockopt call failed otherwise: EACCES for a port
  // below 1024 (macOS refuses a non-root bind of a specific address there),
  // EMFILE, ENOBUFS and the like. The port could not be checked, so it is
  // never read as free, nor as held by someone to name or free: a start is
  // refused with CantCheckPortError.
  kUnknown,
};

// A port the pre-flight's probe did not find free.
struct BlockedPort {
  friend bool operator==(const BlockedPort&, const BlockedPort&) = default;

  uint16_t port = 0;
  // kHeld or kUnknown, never kFree.
  PortProbe probe = PortProbe::kHeld;
};

// A port found in use is probed again every kPortSettleInterval, for up to
// kPortSettleTime in all, before it counts: a port the managed container
// held a moment ago (stopped or removed just before, or Colima's port
// forward, which follows the VM's listeners a few seconds late) is not
// taken for another app's. A port that cannot be checked is not waited
// for: kUnknown does not settle.
inline constexpr base::TimeDelta kPortSettleTime = base::Seconds(5);
inline constexpr base::TimeDelta kPortSettleInterval = base::Milliseconds(250);

// The host port of the first of `publishes` that `probe` (ProbeHostPort)
// answers kUnknown at its address, probing each once, with no wait; none
// when every port can be checked. Port 0 is skipped (no fixed port).
std::optional<uint16_t> FirstUnknownPortWith(
    base::span<const ContainerPublish> publishes,
    base::FunctionRef<PortProbe(uint16_t, PublishAddress)> probe);

// The pre-flight's probe over injected probes. First one probe of every
// port, in order: the first port `probe` answers kUnknown is answered at
// once, before any wait and whatever the other ports hold. Then, in order,
// the first port still kHeld after the settle, or kUnknown during it (the
// wait stops then); none when every port is free. A first answer is reused
// only while nothing has waited; after a wait each port is probed again,
// so one taken during the settle counts. Port 0 is skipped (no
// fixed port to hold). `wait` sleeps; the settle budget is shared by all
// ports, so a call waits at most kPortSettleTime.
std::optional<BlockedPort> FirstBlockedPortWith(
    base::span<const ContainerPublish> publishes,
    base::FunctionRef<PortProbe(uint16_t, PublishAddress)> probe,
    base::FunctionRef<void(base::TimeDelta)> wait);

// The real probes, over ContainerPublishes. Blocking; needs MayBlock and
// base sync primitives.
class PortOps {
 public:
  virtual ~PortOps() = default;
  // CheckPortsWith over IsPortAvailable, lsof and the kernel.
  virtual PortConflicts Check(base::span<const ContainerPublish> publishes) = 0;
  virtual std::vector<uint16_t> Free(
      base::span<const PortConflict> conflicts) = 0;
  // FirstBlockedPortWith over ProbeHostPort. In process: no child.
  virtual std::optional<BlockedPort> FirstNotFree(
      base::span<const ContainerPublish> publishes) = 0;
  // FirstUnknownPortWith over ProbeHostPort: no settle, so it may run while
  // the managed container still holds its ports, before a stop or rm.
  virtual std::optional<uint16_t> FirstUnknown(
      base::span<const ContainerPublish> publishes) = 0;
  // ProbeLoopbackAddress. In process: no child, no settle.
  virtual PortProbe ProbeLoopback(uint16_t port) = 0;
};

class SystemPortOps : public PortOps {
 public:
  PortConflicts Check(base::span<const ContainerPublish> publishes) override;
  std::vector<uint16_t> Free(base::span<const PortConflict> conflicts) override;
  std::optional<BlockedPort> FirstNotFree(
      base::span<const ContainerPublish> publishes) override;
  std::optional<uint16_t> FirstUnknown(
      base::span<const ContainerPublish> publishes) override;
  PortProbe ProbeLoopback(uint16_t port) override;
};

// The binds that test a host port, wherever it is published (C1, 2 Dec
// 15:30, X3 r3 I6: strict): 127.0.0.1:<port>, 0.0.0.0:<port> and
// [::]:<port> with IPV6_V6ONLY, for both kAllInterfaces and kLoopback. Any
// other holder of the port on any of them refuses the start, whatever
// docker's own bind would allow, and so does a bind that cannot tell (C1,
// 3 Dec 00:05; ProbeHostPort). Both ports are published on loopback by
// default (C1, 2 Dec 16:40); a wildcard holder beside a loopback publish
// (Docker's bind would work) is another app on the port all the same, and
// for a future LAN opt-in (kAllInterfaces) a loopback holder would take
// the loopback traffic the browser sends to the container. The managed
// container serving its own ports is told apart afterwards, by its own
// record (PreflightPorts, container_runtime.h), never by the probe or a
// holder's process.
// Each is a bind without listen, with SO_REUSEADDR as Go's listeners
// (Docker Desktop's and Lima's port forwards) set it, so XNU's in_pcbbind
// answers each bind as it would answer docker's bind of that address:
// - A socket bound to the same address and port, listening or not, is
//   EADDRINUSE. A dual-stack [::] socket owns 0.0.0.0 here too, so the
//   0.0.0.0 bind finds it; an IPv6-only one is found by the [::] bind.
// - A holder of another uid on an overlapping address is EADDRINUSE too
//   (in_pcbbind's uid check).
// - Connected sockets on the port, TIME_WAIT included, are not. Without
//   SO_REUSEADDR in_pcbbind's wildcard lookup counts them, and after a
//   stop the connections the browser had to the container stay in
//   TIME_WAIT for 2 MSL (30 s on macOS), past kPortSettleTime: a restart
//   would be refused for an app that is not there. A wildcard bind
//   without it would also count holders of unrelated addresses (a LAN
//   address, say) that docker's bind does not conflict with.
// IPV6_V6ONLY keeps the [::] bind to IPv6 whatever net.inet6.ip6.v6only
// says; IPv4 is the explicit binds. No listen: the conflict test is in
// bind, and a listener on 0.0.0.0 or [::] could make the macOS
// application firewall ask the user to allow incoming connections.
//
// The pre-flight's probe (C1, 3 Dec 00:05: fail closed). All three binds
// always run, and the worst answer counts:
// - kUnknown when any socket, setsockopt or bind call fails other than
//   with EADDRINUSE (EACCES for a port below 1024, EMFILE, ENOBUFS),
//   whatever the other binds found. The one exception is a host without
//   IPv6: the [::] bind failing with EAFNOSUPPORT or EADDRNOTAVAIL is
//   ignored, as the IPv4 binds still cover the port.
// - else kHeld when a bind fails with EADDRINUSE;
// - else kFree.
// `address`, where docker publishes the port, does not narrow the binds.
// Non-blocking calls only (socket, setsockopt, bind, close).
PortProbe ProbeHostPort(uint16_t port, PublishAddress address);

// is_port_available, for Check and Free: ProbeHostPort is kFree. Unlike
// Tauri (127.0.0.1 only, then listen) it tests all three addresses. A port
// that cannot be checked is not available: Check lists it, and Free's
// recheck keeps it blocked.
bool IsPortAvailable(uint16_t port, PublishAddress address);

// Whether a socket holds exactly 127.0.0.1:<port> (self c1-1530 r2 m2):
// the 127.0.0.1 bind alone, with SO_REUSEADDR as above. kHeld when it fails
// with EADDRINUSE. Beside a listener on 0.0.0.0 or [::] (a managed
// container published on every interface) that bind works, because
// in_pcbbind then looks only for the exact address; only a socket bound to
// 127.0.0.1 itself, or a holder of another uid, makes it fail. kUnknown
// when the socket, setsockopt or bind call fails otherwise (EACCES for a
// port below 1024; C1, 3 Dec 00:05). Non-blocking calls only.
PortProbe ProbeLoopbackAddress(uint16_t port);

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_PORT_CHECK_H_
