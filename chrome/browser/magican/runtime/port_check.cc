// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/port_check.h"

#include <CoreFoundation/CoreFoundation.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <set>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/process_handle.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "base/time/time.h"
#include "chrome/browser/magican/runtime/runtime_paths.h"
#include "chrome/browser/magican/runtime/tool_runner.h"

namespace magican::runtime {
namespace {

constexpr size_t kMaxFreePorts = 64;
constexpr base::TimeDelta kProbeTimeout = base::Seconds(10);
// kill_port_holder's wait for the port to be released.
constexpr base::TimeDelta kReleaseWait = base::Milliseconds(500);
// Holders described per port. A port with more is left with none
// described, so it stays unverified (IdentifyPortHolders).
constexpr size_t kMaxHoldersPerPort = 16;

// Host port forwarders of the container runtimes, by executable name
// (IsRuntimeForwarder).
constexpr auto kForwarderNames = std::to_array<std::string_view>({
    "com.docker.backend",
    "com.docker.vpnkit",
    "vpnkit-bridge",
    "docker-proxy",
    "limactl",
    "container-runtime-linux",
    "container-apiserver",
});
constexpr std::string_view kAppleContainerPrefix = "com.apple.container";

bool IsAppBundleName(std::string_view name) {
  return name.size() > 4 &&
         base::EndsWith(name, ".app", base::CompareCase::INSENSITIVE_ASCII);
}

// Not shown: C0 and C1 controls, the soft hyphen (U+00AD), the combining
// grapheme joiner (U+034F), the Arabic letter mark (U+061C), the Hangul
// fillers (U+115F, U+1160, U+3164, U+FFA0), the Mongolian vowel separator
// (U+180E), zero-width and bidirectional formatting characters, line and
// paragraph separators, the variation selectors (U+FE00-FE0F), the byte
// order mark, and the interlinear annotation characters (U+FFF9-FFFB).
bool IsHiddenOrControl(char16_t c) {
  return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x00AD || c == 0x034F ||
         c == 0x061C || c == 0x115F || c == 0x1160 || c == 0x180E ||
         (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) ||
         (c >= 0x2060 && c <= 0x2069) || c == 0x3164 ||
         (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || c == 0xFFA0 ||
         (c >= 0xFFF9 && c <= 0xFFFB);
}

// A tag character (U+E0000-E007F, invisible) as its UTF-16 pair: U+DB40,
// then U+DC00-DC7F.
bool IsTagCharacter(char16_t lead, char16_t trail) {
  return lead == 0xDB40 && trail >= 0xDC00 && trail <= 0xDC7F;
}

bool IsLeadSurrogate(char16_t c) {
  return c >= 0xD800 && c <= 0xDBFF;
}

// CFBundleDisplayName, else CFBundleName, of an Info.plist's bytes, the
// first that passes SanitizeAppName.
std::optional<std::string> InfoPlistName(std::string_view contents) {
  base::apple::ScopedCFTypeRef<CFDataRef> data(CFDataCreate(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(contents.data()),
      static_cast<CFIndex>(contents.size())));
  if (!data) {
    return std::nullopt;
  }
  base::apple::ScopedCFTypeRef<CFPropertyListRef> plist(
      CFPropertyListCreateWithData(kCFAllocatorDefault, data.get(),
                                   kCFPropertyListImmutable, nullptr, nullptr));
  const CFDictionaryRef info =
      base::apple::CFCast<CFDictionaryRef>(plist.get());
  if (!info) {
    return std::nullopt;
  }
  for (const CFStringRef key :
       {CFSTR("CFBundleDisplayName"), kCFBundleNameKey}) {
    const CFStringRef value =
        base::apple::GetValueFromDictionary<CFStringRef>(info, key);
    if (!value) {
      continue;
    }
    if (std::optional<std::string> name =
            SanitizeAppName(base::SysCFStringRefToUTF8(value))) {
      return name;
    }
  }
  return std::nullopt;
}

// The bytes of <bundle>/Contents/Info.plist (AppNameForExecutable): lstat
// must find a regular file of at most kMaxInfoPlistBytes, and the file
// opened without following a link or waiting for a FIFO's writer must
// still be that file. None otherwise.
std::optional<std::string> ReadInfoPlist(const base::FilePath& bundle) {
  const base::FilePath path = bundle.Append("Contents").Append("Info.plist");
  struct stat checked = {};
  if (lstat(path.value().c_str(), &checked) != 0 || !S_ISREG(checked.st_mode) ||
      checked.st_size < 0 ||
      static_cast<uint64_t>(checked.st_size) > kMaxInfoPlistBytes) {
    return std::nullopt;
  }
  const base::ScopedFD fd(HANDLE_EINTR(open(
      path.value().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  if (!fd.is_valid()) {
    return std::nullopt;
  }
  struct stat opened = {};
  if (fstat(fd.get(), &opened) != 0 || !S_ISREG(opened.st_mode) ||
      opened.st_dev != checked.st_dev || opened.st_ino != checked.st_ino ||
      opened.st_size != checked.st_size) {
    return std::nullopt;
  }
  std::string contents(static_cast<size_t>(opened.st_size), '\0');
  if (!contents.empty() &&
      !base::ReadFromFD(fd.get(), base::span<char>(contents))) {
    return std::nullopt;
  }
  return contents;
}

// identify_port_holder_unix (port_check.rs:84-118) for every pid lsof lists,
// each described by the kernel, in process: no `ps`.
std::vector<PortHolder> IdentifyPortHolders(uint16_t port) {
  std::vector<PortHolder> holders;
  const ToolResult lsof =
      RunTool(base::FilePath(kLsofPath), LsofArgs(port), kProbeTimeout);
  if (!lsof.success()) {
    return holders;
  }
  const std::vector<uint32_t> pids = ParseLsofPids(lsof.out);
  // More than are described: none is, so the port stays unverified.
  if (pids.size() > kMaxHoldersPerPort) {
    return holders;
  }
  for (const uint32_t pid : pids) {
    PortHolder& holder = holders.emplace_back(pid);
    if (pid > 0 &&
        pid <= static_cast<uint32_t>(std::numeric_limits<pid_t>::max())) {
      holder.executable =
          base::GetProcessExecutablePath(static_cast<base::ProcessHandle>(pid));
      holder.app_name = AppNameForExecutable(holder.executable);
    }
  }
  return holders;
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

int LastErrno() {
  return errno != 0 ? errno : EINVAL;
}

// One of ProbeHostPort's binds (port_check.h): a new TCP socket of
// `family` with SO_REUSEADDR, and IPV6_V6ONLY for IPv6, bound to `address`
// and closed again, never listening. 0 when the bind worked, else the
// errno of the call that failed.
int BindError(int family, const sockaddr* address, socklen_t length) {
  base::ScopedFD fd(socket(family, SOCK_STREAM, 0));
  if (!fd.is_valid()) {
    return LastErrno();
  }
  fcntl(fd.get(), F_SETFD, FD_CLOEXEC);
  const int one = 1;
  if (setsockopt(fd.get(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) != 0 ||
      (family == AF_INET6 && setsockopt(fd.get(), IPPROTO_IPV6, IPV6_V6ONLY,
                                        &one, sizeof(one)) != 0) ||
      bind(fd.get(), address, length) != 0) {
    return LastErrno();
  }
  return 0;
}

// BindError for <host>:<port>, `host` in host byte order.
int BindIPv4Error(in_addr_t host, uint16_t port) {
  sockaddr_in address = {};
  address.sin_len = sizeof(address);
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(host);
  return BindError(AF_INET, reinterpret_cast<const sockaddr*>(&address),
                   sizeof(address));
}

// BindError for [::]:<port>, IPv6 only.
int BindIPv6AnyError(uint16_t port) {
  sockaddr_in6 address = {};
  address.sin6_len = sizeof(address);
  address.sin6_family = AF_INET6;
  address.sin6_port = htons(port);
  address.sin6_addr = in6addr_any;
  return BindError(AF_INET6, reinterpret_cast<const sockaddr*>(&address),
                   sizeof(address));
}

// One bind's answer (C1, 3 Dec 00:05): EADDRINUSE is held, and any other
// failure is unknown.
PortProbe ProbeOf(int bind_error) {
  if (bind_error == 0) {
    return PortProbe::kFree;
  }
  return bind_error == EADDRINUSE ? PortProbe::kHeld : PortProbe::kUnknown;
}

// The worse of two answers: unknown, then held, then free.
PortProbe Worse(PortProbe a, PortProbe b) {
  if (a == PortProbe::kUnknown || b == PortProbe::kUnknown) {
    return PortProbe::kUnknown;
  }
  if (a == PortProbe::kHeld || b == PortProbe::kHeld) {
    return PortProbe::kHeld;
  }
  return PortProbe::kFree;
}

// Whether the [::] bind failed only because this host has no IPv6.
bool IsNoIPv6(int bind_error) {
  return bind_error == EAFNOSUPPORT || bind_error == EADDRNOTAVAIL;
}

}  // namespace

PortHolder::PortHolder() = default;
PortHolder::PortHolder(uint32_t pid) : pid(pid) {}
PortHolder::PortHolder(const PortHolder&) = default;
PortHolder::PortHolder(PortHolder&&) = default;
PortHolder& PortHolder::operator=(const PortHolder&) = default;
PortHolder& PortHolder::operator=(PortHolder&&) = default;
PortHolder::~PortHolder() = default;

PortConflict::PortConflict() = default;
PortConflict::PortConflict(uint16_t port, std::vector<PortHolder> holders)
    : port(port), holders(std::move(holders)) {
  is_own_container =
      !this->holders.empty() &&
      std::ranges::all_of(this->holders, [](const PortHolder& holder) {
        return IsRuntimeForwarder(holder.executable);
      });
}
PortConflict::PortConflict(const PortConflict&) = default;
PortConflict::PortConflict(PortConflict&&) = default;
PortConflict& PortConflict::operator=(const PortConflict&) = default;
PortConflict& PortConflict::operator=(PortConflict&&) = default;
PortConflict::~PortConflict() = default;

std::array<ContainerPublish, 2> ContainerPublishes(uint16_t magician_port,
                                                   uint16_t magicutor_port,
                                                   bool expose_lan) {
  return {{{.host_port = magician_port,
            .container_port = kMagicianContainerPort,
            .address = expose_lan ? PublishAddress::kAllInterfaces
                                  : PublishAddress::kLoopback},
           // Never on every interface, whatever the opt-in says.
           {.host_port = magicutor_port,
            .container_port = kMagicutorContainerPort,
            .address = PublishAddress::kLoopback}}};
}

std::array<ContainerPublish, 2> ContainerPublishes(
    const RuntimeConfig& config) {
  return ContainerPublishes(config.magician_port, config.magicutor_port,
                            config.expose_lan);
}

std::vector<std::string> LsofArgs(uint16_t port) {
  return {"-i", base::StrCat({":", base::NumberToString(port)}), "-t",
          "-sTCP:LISTEN"};
}

std::vector<std::string> KillArgs(uint32_t pid, bool force) {
  if (force) {
    return {"-9", base::NumberToString(pid)};
  }
  return {base::NumberToString(pid)};
}

std::vector<uint32_t> ParseLsofPids(std::string_view out) {
  std::vector<uint32_t> pids;
  for (std::string_view line : base::SplitStringPiece(
           out, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    uint32_t pid = 0;
    if (base::StringToUint(line, &pid) && !std::ranges::contains(pids, pid)) {
      pids.push_back(pid);
    }
  }
  return pids;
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

bool IsRuntimeForwarder(const base::FilePath& executable) {
  if (executable.empty()) {
    return false;
  }
  const std::string name = executable.BaseName().value();
  return std::ranges::contains(kForwarderNames, std::string_view(name)) ||
         name.starts_with(kAppleContainerPrefix);
}

base::FilePath OutermostAppBundle(const base::FilePath& executable) {
  if (!executable.IsAbsolute()) {
    return base::FilePath();
  }
  const std::vector<std::string> parts = executable.GetComponents();
  base::FilePath path;
  size_t seen = 0;
  for (const std::string& part : parts) {
    path = path.empty() ? base::FilePath(part) : path.Append(part);
    ++seen;
    // The executable itself is never the bundle.
    if (seen < parts.size() && IsAppBundleName(part)) {
      return path;
    }
  }
  return base::FilePath();
}

std::optional<std::string> SanitizeAppName(std::string_view name) {
  if (!base::IsStringUTF8(name)) {
    return std::nullopt;
  }
  const std::u16string text = base::UTF8ToUTF16(name);
  std::u16string kept;
  for (size_t i = 0; i < text.size(); ++i) {
    const char16_t c = text[i];
    if (c == u'/') {
      return std::nullopt;
    }
    if (i + 1 < text.size() && IsTagCharacter(c, text[i + 1])) {
      // Both halves of the pair go.
      ++i;
      continue;
    }
    if (!IsHiddenOrControl(c)) {
      kept.push_back(c);
    }
  }
  std::u16string shown(base::TrimWhitespace(kept, base::TRIM_ALL));
  if (shown.size() > kMaxAppNameLength) {
    shown.resize(kMaxAppNameLength);
    if (IsLeadSurrogate(shown.back())) {
      shown.pop_back();
    }
    shown = std::u16string(base::TrimWhitespace(shown, base::TRIM_TRAILING));
  }
  if (shown.empty()) {
    return std::nullopt;
  }
  return base::UTF16ToUTF8(shown);
}

std::vector<base::FilePath> AppNameRoots(const base::FilePath& home) {
  std::vector<base::FilePath> roots = {base::FilePath("/Applications"),
                                       base::FilePath("/System/Applications")};
  if (home.IsAbsolute()) {
    roots.push_back(home.Append("Applications"));
  }
  return roots;
}

std::optional<std::string> AppNameForExecutable(
    const base::FilePath& executable,
    base::span<const base::FilePath> app_roots) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const base::FilePath bundle = OutermostAppBundle(executable);
  if (bundle.empty() || bundle.ReferencesParent() ||
      !std::ranges::any_of(app_roots, [&bundle](const base::FilePath& root) {
        return root.IsAbsolute() && root.IsParent(bundle);
      })) {
    return std::nullopt;
  }
  if (const std::optional<std::string> contents = ReadInfoPlist(bundle)) {
    if (std::optional<std::string> name = InfoPlistName(*contents)) {
      return name;
    }
  }
  // What Finder shows for a bundle without a name of its own.
  return SanitizeAppName(bundle.BaseName().RemoveFinalExtension().value());
}

std::optional<std::string> AppNameForExecutable(
    const base::FilePath& executable) {
  const std::vector<base::FilePath> roots = AppNameRoots(HomeDirectory());
  return AppNameForExecutable(executable, roots);
}

bool MayKill(uint32_t pid, uint32_t self) {
  return pid > 1 && pid != self &&
         pid <= static_cast<uint32_t>(std::numeric_limits<pid_t>::max());
}

PortConflicts CheckPortsWith(
    base::span<const ContainerPublish> publishes,
    base::FunctionRef<bool(uint16_t, PublishAddress)> available,
    base::FunctionRef<std::vector<PortHolder>(uint16_t)> holders) {
  PortConflicts conflicts;
  for (const ContainerPublish& publish : publishes) {
    const uint16_t port = publish.host_port;
    if (available(port, publish.address)) {
      continue;
    }
    conflicts.emplace_back(port, holders(port));
    conflicts.back().address = publish.address;
  }
  return conflicts;
}

std::vector<uint16_t> FreeConflictsWith(
    base::span<const PortConflict> conflicts,
    base::FunctionRef<bool(uint16_t, uint32_t)> holds,
    base::FunctionRef<bool(uint32_t)> kill,
    base::FunctionRef<bool(uint16_t, PublishAddress)> available) {
  std::vector<uint16_t> still_blocked;
  const auto blocked = [&still_blocked](uint16_t port) {
    if (!std::ranges::contains(still_blocked, port)) {
      still_blocked.push_back(port);
    }
  };
  std::set<uint32_t> killed;
  for (const PortConflict& conflict : conflicts) {
    bool freed = !conflict.holders.empty();
    for (const PortHolder& holder : conflict.holders) {
      if (IsRuntimeForwarder(holder.executable)) {
        freed = false;
        continue;
      }
      if (!killed.contains(holder.pid) && holds(conflict.port, holder.pid)) {
        if (!kill(holder.pid)) {
          freed = false;
          continue;
        }
        killed.insert(holder.pid);
      }
    }
    if (!freed || !available(conflict.port, conflict.address)) {
      blocked(conflict.port);
    }
  }
  return still_blocked;
}

base::DictValue PortCheckToValue(base::span<const PortConflict> conflicts) {
  base::ListValue list;
  for (const PortConflict& conflict : conflicts) {
    const std::optional<std::string> app_name = ConflictAppName(conflict);
    list.Append(
        base::DictValue()
            .Set("port", conflict.port)
            .Set("app_name", app_name ? base::Value(*app_name) : base::Value())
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

std::optional<std::vector<uint16_t>> ParseFreePortsArgs(
    const base::Value* args) {
  if (!args || !args->is_dict() || args->GetDict().size() != 1) {
    return std::nullopt;
  }
  const base::ListValue* ports = args->GetDict().FindList("ports");
  if (!ports || ports->size() > kMaxFreePorts) {
    return std::nullopt;
  }
  std::vector<uint16_t> parsed;
  for (const base::Value& port : *ports) {
    if (!port.is_int() || port.GetInt() < 1 ||
        port.GetInt() > std::numeric_limits<uint16_t>::max()) {
      return std::nullopt;
    }
    parsed.push_back(static_cast<uint16_t>(port.GetInt()));
  }
  return parsed;
}

PortConflicts ConflictsForPorts(base::span<const uint16_t> ports,
                                base::span<const PortConflict> last_check) {
  PortConflicts chosen;
  for (const PortConflict& conflict : last_check) {
    if (std::ranges::contains(ports, conflict.port)) {
      chosen.push_back(conflict);
    }
  }
  return chosen;
}

std::string PortInUseError(uint16_t port,
                           const std::optional<std::string>& app_name) {
  if (app_name) {
    return base::StrCat(
        {"Port ", base::NumberToString(port), " is in use by ", *app_name});
  }
  return base::StrCat({"Port ", base::NumberToString(port),
                       " is already in use by another app"});
}

std::string CantCheckPortError(uint16_t port) {
  return base::StrCat({"Can't check port ", base::NumberToString(port)});
}

std::optional<std::string> ConflictAppName(const PortConflict& conflict) {
  if (conflict.holders.empty()) {
    return std::nullopt;
  }
  const auto other =
      std::ranges::find_if(conflict.holders, [](const PortHolder& holder) {
        return !IsRuntimeForwarder(holder.executable);
      });
  return other != conflict.holders.end() ? other->app_name
                                         : conflict.holders.front().app_name;
}

std::optional<uint16_t> FirstUnknownPortWith(
    base::span<const ContainerPublish> publishes,
    base::FunctionRef<PortProbe(uint16_t, PublishAddress)> probe) {
  for (const ContainerPublish& publish : publishes) {
    if (publish.host_port != 0 &&
        probe(publish.host_port, publish.address) == PortProbe::kUnknown) {
      return publish.host_port;
    }
  }
  return std::nullopt;
}

std::optional<BlockedPort> FirstBlockedPortWith(
    base::span<const ContainerPublish> publishes,
    base::FunctionRef<PortProbe(uint16_t, PublishAddress)> probe,
    base::FunctionRef<void(base::TimeDelta)> wait) {
  // One probe of every port first. A port that cannot be checked refuses
  // at once (C1, 3 Dec 00:05): no settle, and no held port before it gets
  // a wait, an inspect or lsof.
  std::vector<PortProbe> first;
  first.reserve(publishes.size());
  for (const ContainerPublish& publish : publishes) {
    const PortProbe found = publish.host_port == 0
                                ? PortProbe::kFree
                                : probe(publish.host_port, publish.address);
    if (found == PortProbe::kUnknown) {
      return BlockedPort{.port = publish.host_port,
                         .probe = PortProbe::kUnknown};
    }
    first.push_back(found);
  }
  base::TimeDelta waited;
  for (size_t i = 0; i < publishes.size(); ++i) {
    const ContainerPublish& publish = publishes[i];
    if (publish.host_port == 0) {
      continue;
    }
    // The first answer is used only while nothing has waited: after a
    // settle it may be seconds old, and a port taken meanwhile must count.
    PortProbe found =
        waited.is_zero() ? first[i] : probe(publish.host_port, publish.address);
    // Only a held port settles; one that turns unknown stops the wait.
    while (found == PortProbe::kHeld && waited < kPortSettleTime) {
      wait(kPortSettleInterval);
      waited += kPortSettleInterval;
      found = probe(publish.host_port, publish.address);
    }
    if (found != PortProbe::kFree) {
      return BlockedPort{.port = publish.host_port, .probe = found};
    }
  }
  return std::nullopt;
}

PortConflicts SystemPortOps::Check(
    base::span<const ContainerPublish> publishes) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return CheckPortsWith(publishes, &IsPortAvailable, &IdentifyPortHolders);
}

std::vector<uint16_t> SystemPortOps::Free(
    base::span<const PortConflict> conflicts) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return FreeConflictsWith(conflicts, &StillHoldsPort, &KillPortHolder,
                           &IsPortAvailable);
}

std::optional<BlockedPort> SystemPortOps::FirstNotFree(
    base::span<const ContainerPublish> publishes) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  return FirstBlockedPortWith(publishes, &ProbeHostPort,
                              &base::PlatformThread::Sleep);
}

std::optional<uint16_t> SystemPortOps::FirstUnknown(
    base::span<const ContainerPublish> publishes) {
  return FirstUnknownPortWith(publishes, &ProbeHostPort);
}

PortProbe ProbeHostPort(uint16_t port, PublishAddress /*address*/) {
  // Every bind runs, so a held address never hides one that cannot be
  // checked.
  const PortProbe ipv4 = Worse(ProbeOf(BindIPv4Error(INADDR_LOOPBACK, port)),
                               ProbeOf(BindIPv4Error(INADDR_ANY, port)));
  const int ipv6 = BindIPv6AnyError(port);
  return IsNoIPv6(ipv6) ? ipv4 : Worse(ipv4, ProbeOf(ipv6));
}

bool IsPortAvailable(uint16_t port, PublishAddress address) {
  return ProbeHostPort(port, address) == PortProbe::kFree;
}

PortProbe SystemPortOps::ProbeLoopback(uint16_t port) {
  return ProbeLoopbackAddress(port);
}

PortProbe ProbeLoopbackAddress(uint16_t port) {
  return ProbeOf(BindIPv4Error(INADDR_LOOPBACK, port));
}

}  // namespace magican::runtime
