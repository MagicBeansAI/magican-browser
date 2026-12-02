// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/port_check.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <limits>
#include <set>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

namespace magican::runtime {
namespace {

constexpr size_t kMaxFreePortsPids = 64;
constexpr base::TimeDelta kProbeTimeout = base::Seconds(10);
// kill_port_holder's wait for the port to be released.
constexpr base::TimeDelta kReleaseWait = base::Milliseconds(500);

std::string JoinPorts(base::span<const uint16_t> ports) {
  std::string joined;
  for (uint16_t port : ports) {
    if (!joined.empty()) {
      joined += ", ";
    }
    joined += base::NumberToString(port);
  }
  return joined;
}

// identify_port_holder_unix + get_process_name (port_check.rs:84-118).
std::optional<PortHolder> IdentifyPortHolder(uint16_t port) {
  const ToolResult lsof =
      RunTool(base::FilePath(kLsofPath), LsofArgs(port), kProbeTimeout);
  if (!lsof.success()) {
    return std::nullopt;
  }
  const std::optional<uint32_t> pid = ParseLsofPid(lsof.out);
  if (!pid) {
    return std::nullopt;
  }
  const ToolResult ps =
      RunTool(base::FilePath(kPsPath), PsArgs(*pid), kProbeTimeout);
  return PortHolder(*pid,
                    ps.success() ? ParseProcessName(ps.out) : std::nullopt);
}

// Whether lsof still lists `pid` as listening on `port`.
bool StillHoldsPort(uint16_t port, uint32_t pid) {
  const ToolResult lsof =
      RunTool(base::FilePath(kLsofPath), LsofArgs(port), kProbeTimeout);
  return lsof.success() && LsofListsPid(lsof.out, pid);
}

// kill_port_holder (port_check.rs:121-150): SIGTERM, then SIGKILL when that
// fails, then half a second for the port to be released.
bool KillPortHolder(uint32_t pid) {
  if (!MayKill(pid, static_cast<uint32_t>(getpid()))) {
    return false;
  }
  if (!RunTool(base::FilePath(kKillPath), KillArgs(pid, /*force=*/false),
               kProbeTimeout)
           .success() &&
      !RunTool(base::FilePath(kKillPath), KillArgs(pid, /*force=*/true),
               kProbeTimeout)
           .success()) {
    return false;
  }
  base::PlatformThread::Sleep(kReleaseWait);
  return true;
}

// is_port_available's bind of 127.0.0.1:<port> (SO_REUSEADDR, then listen):
// 0 when both worked, else the errno of the call that failed.
int BindLoopbackError(uint16_t port) {
  base::ScopedFD fd(socket(AF_INET, SOCK_STREAM, 0));
  if (!fd.is_valid()) {
    return errno != 0 ? errno : EINVAL;
  }
  fcntl(fd.get(), F_SETFD, FD_CLOEXEC);
  const int one = 1;
  setsockopt(fd.get(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in address = {};
  address.sin_len = sizeof(address);
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(fd.get(), reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0 ||
      listen(fd.get(), 128) != 0) {
    return errno != 0 ? errno : EINVAL;
  }
  return 0;
}

base::Value OptionalString(const std::optional<std::string>& value) {
  return value ? base::Value(*value) : base::Value();
}

}  // namespace

PortConflict::PortConflict() = default;
PortConflict::PortConflict(uint16_t port,
                           std::optional<uint32_t> pid,
                           std::optional<std::string> process_name,
                           bool is_own_container)
    : port(port),
      pid(pid),
      process_name(std::move(process_name)),
      is_own_container(is_own_container) {}
PortConflict::PortConflict(const PortConflict&) = default;
PortConflict::PortConflict(PortConflict&&) = default;
PortConflict& PortConflict::operator=(const PortConflict&) = default;
PortConflict& PortConflict::operator=(PortConflict&&) = default;
PortConflict::~PortConflict() = default;

std::vector<uint16_t> ContainerHostPorts(const RuntimeConfig& config) {
  return {config.magician_port, config.magicutor_port};
}

std::vector<std::string> LsofArgs(uint16_t port) {
  return {"-i", base::StrCat({":", base::NumberToString(port)}), "-t",
          "-sTCP:LISTEN"};
}

std::vector<std::string> PsArgs(uint32_t pid) {
  return {"-p", base::NumberToString(pid), "-o", "comm="};
}

std::vector<std::string> KillArgs(uint32_t pid, bool force) {
  if (force) {
    return {"-9", base::NumberToString(pid)};
  }
  return {base::NumberToString(pid)};
}

std::optional<uint32_t> ParseLsofPid(std::string_view out) {
  const size_t end = out.find('\n');
  const std::string_view line = base::TrimWhitespaceASCII(
      end == std::string_view::npos ? out : out.substr(0, end), base::TRIM_ALL);
  uint32_t pid = 0;
  if (!base::StringToUint(line, &pid)) {
    return std::nullopt;
  }
  return pid;
}

bool LsofListsPid(std::string_view out, uint32_t pid) {
  for (std::string_view line : base::SplitStringPiece(
           out, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    uint32_t listed = 0;
    if (base::StringToUint(line, &listed) && listed == pid) {
      return true;
    }
  }
  return false;
}

std::optional<std::string> ParseProcessName(std::string_view out) {
  const std::string_view name = base::TrimWhitespaceASCII(out, base::TRIM_ALL);
  if (name.empty()) {
    return std::nullopt;
  }
  return std::string(name);
}

bool IsOwnHolder(const std::optional<std::string>& process_name,
                 std::string_view container_name) {
  if (!process_name) {
    return false;
  }
  const std::string_view name = *process_name;
  // An empty name is in every string; it matches no holder (self r1 m1).
  return (!container_name.empty() &&
          name.find(container_name) != std::string_view::npos) ||
         name.find("docker-proxy") != std::string_view::npos ||
         name.find("com.apple.container") != std::string_view::npos;
}

bool MayKill(uint32_t pid, uint32_t self) {
  return pid > 1 && pid != self &&
         pid <= static_cast<uint32_t>(std::numeric_limits<pid_t>::max());
}

PortConflicts CheckPortsWith(
    base::span<const uint16_t> ports,
    std::string_view container_name,
    base::FunctionRef<bool(uint16_t)> available,
    base::FunctionRef<std::optional<PortHolder>(uint16_t)> holder) {
  PortConflicts conflicts;
  for (uint16_t port : ports) {
    if (available(port)) {
      continue;
    }
    const std::optional<PortHolder> found = holder(port);
    if (!found) {
      conflicts.emplace_back(port, std::nullopt, std::nullopt, false);
      continue;
    }
    const bool own = IsOwnHolder(found->second, container_name);
    conflicts.emplace_back(port, found->first, found->second, own);
  }
  return conflicts;
}

std::vector<uint16_t> FreeConflictsWith(
    base::span<const PortConflict> conflicts,
    base::FunctionRef<bool(uint16_t, uint32_t)> holds,
    base::FunctionRef<bool(uint32_t)> kill,
    base::FunctionRef<bool(uint16_t)> available) {
  std::vector<uint16_t> still_blocked;
  std::set<uint32_t> killed;
  for (const PortConflict& conflict : conflicts) {
    if (!conflict.pid) {
      still_blocked.push_back(conflict.port);
      continue;
    }
    const uint32_t pid = *conflict.pid;
    if (!killed.contains(pid) && holds(conflict.port, pid)) {
      if (!kill(pid)) {
        still_blocked.push_back(conflict.port);
        continue;
      }
      killed.insert(pid);
    }
    if (!available(conflict.port)) {
      still_blocked.push_back(conflict.port);
    }
  }
  return still_blocked;
}

base::DictValue PortCheckToValue(base::span<const PortConflict> conflicts) {
  base::ListValue list;
  for (const PortConflict& conflict : conflicts) {
    list.Append(base::DictValue()
                    .Set("port", conflict.port)
                    .Set("pid", conflict.pid ? base::Value(static_cast<int>(
                                                   *conflict.pid))
                                             : base::Value())
                    .Set("process_name", OptionalString(conflict.process_name))
                    .Set("is_own_container", conflict.is_own_container));
  }
  return base::DictValue().Set("conflicts", std::move(list));
}

base::ListValue PortsToValue(base::span<const uint16_t> ports) {
  base::ListValue list;
  for (uint16_t port : ports) {
    list.Append(port);
  }
  return list;
}

std::optional<std::vector<uint32_t>> ParseFreePortsArgs(
    const base::Value* args) {
  if (!args || !args->is_dict() || args->GetDict().size() != 1) {
    return std::nullopt;
  }
  const base::ListValue* pids = args->GetDict().FindList("pids");
  if (!pids || pids->size() > kMaxFreePortsPids) {
    return std::nullopt;
  }
  std::vector<uint32_t> parsed;
  for (const base::Value& pid : *pids) {
    if (!pid.is_int() || pid.GetInt() < 0) {
      return std::nullopt;
    }
    parsed.push_back(static_cast<uint32_t>(pid.GetInt()));
  }
  return parsed;
}

PortConflicts ConflictsForPids(base::span<const uint32_t> pids,
                               base::span<const PortConflict> last_check) {
  PortConflicts chosen;
  for (const PortConflict& conflict : last_check) {
    if (conflict.pid && std::ranges::contains(pids, *conflict.pid)) {
      chosen.push_back(conflict);
    }
  }
  return chosen;
}

std::string StillBlockedError(base::span<const uint16_t> ports) {
  return base::StrCat(
      {"Port(s) ", JoinPorts(ports),
       " still in use after cleanup. Stop the conflicting process or change "
       "ports in Settings."});
}

std::string PortInUseError(uint16_t port) {
  return base::StrCat({"Port ", base::NumberToString(port),
                       " is already in use by another app"});
}

std::string ForeignConflictError(base::span<const PortConflict> foreign) {
  std::string detail;
  for (const PortConflict& conflict : foreign) {
    if (!detail.empty()) {
      detail += "; ";
    }
    const std::string_view who = conflict.process_name
                                     ? std::string_view(*conflict.process_name)
                                     : std::string_view("unknown process");
    base::StrAppend(&detail, {"port ", base::NumberToString(conflict.port),
                              " used by ", who});
    if (conflict.pid) {
      base::StrAppend(&detail,
                      {" (pid ", base::NumberToString(*conflict.pid), ")"});
    }
  }
  return base::StrCat({"Cannot start: ", detail,
                       ". Free the port(s) or change them in Settings."});
}

std::optional<uint16_t> FirstPortInUseWith(
    base::span<const uint16_t> ports,
    base::FunctionRef<bool(uint16_t)> in_use,
    base::FunctionRef<void(base::TimeDelta)> wait) {
  base::TimeDelta waited;
  for (uint16_t port : ports) {
    if (port == 0) {
      continue;
    }
    bool busy = in_use(port);
    while (busy && waited < kPortSettleTime) {
      wait(kPortSettleInterval);
      waited += kPortSettleInterval;
      busy = in_use(port);
    }
    if (busy) {
      return port;
    }
  }
  return std::nullopt;
}

PortConflicts SystemPortOps::Check(base::span<const uint16_t> ports,
                                   std::string_view container_name) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return CheckPortsWith(ports, container_name, &IsPortAvailable,
                        &IdentifyPortHolder);
}

std::vector<uint16_t> SystemPortOps::Free(
    base::span<const PortConflict> conflicts) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return FreeConflictsWith(conflicts, &StillHoldsPort, &KillPortHolder,
                           &IsPortAvailable);
}

std::optional<uint16_t> SystemPortOps::FirstInUse(
    base::span<const uint16_t> ports) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return FirstPortInUseWith(ports, &IsLocalPortInUse,
                            &base::PlatformThread::Sleep);
}

bool IsPortAvailable(uint16_t port) {
  return BindLoopbackError(port) == 0;
}

bool IsLocalPortInUse(uint16_t port) {
  return BindLoopbackError(port) == EADDRINUSE;
}

}  // namespace magican::runtime
