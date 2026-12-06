// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/apps_owner/private_cua_daemon.h"

#include <fcntl.h>
#include <mach/message.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <utility>

#include "base/apple/foundation_util.h"
#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/posix/eintr_wrapper.h"
#include "base/process/kill.h"
#include "base/process/launch.h"
#include "base/threading/platform_thread.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/browser/magican/apps_owner/cua_artifact.h"
#include "chrome/browser/magican/os/browser_accessibility_control_mac.h"

namespace magican::apps_owner {
namespace {

constexpr char kPrivateRun[] = "cua-run";
constexpr char kSocket[] = "d.sock";
constexpr char kPidFile[] = "d.pid";
constexpr auto kReadyInterval = base::Milliseconds(150);

using base::apple::ScopedCFTypeRef;

ScopedCFTypeRef<CFDataRef> CopyCdhash(SecStaticCodeRef code) {
  ScopedCFTypeRef<CFDictionaryRef> signature;
  if (SecCodeCopySigningInformation(code, kSecCSSigningInformation,
                                    signature.InitializeInto()) !=
      errSecSuccess) {
    return ScopedCFTypeRef<CFDataRef>();
  }
  CFDataRef hash = base::apple::CFCast<CFDataRef>(
      CFDictionaryGetValue(signature.get(), kSecCodeInfoUnique));
  return ScopedCFTypeRef<CFDataRef>(hash, base::scoped_policy::RETAIN);
}

bool AddressFor(const base::FilePath& path, sockaddr_un& address) {
  address.sun_family = AF_UNIX;
  if (path.value().size() >= sizeof(address.sun_path)) {
    return false;
  }
  auto bytes = base::span(address.sun_path);
  bytes.first(path.value().size()).copy_from(base::span(path.value()));
  return true;
}

base::ScopedFD Connect(const base::FilePath& path,
                       int* connect_error = nullptr) {
  sockaddr_un address = {};
  if (!AddressFor(path, address)) {
    return {};
  }
  base::ScopedFD socket(HANDLE_EINTR(::socket(AF_UNIX, SOCK_STREAM, 0)));
  if (!socket.is_valid() ||
      HANDLE_EINTR(fcntl(socket.get(), F_SETFD, FD_CLOEXEC)) < 0 ||
      HANDLE_EINTR(fcntl(socket.get(), F_SETFL, O_NONBLOCK)) < 0) {
    return {};
  }
  const int ignore_sigpipe = 1;
  if (setsockopt(socket.get(), SOL_SOCKET, SO_NOSIGPIPE, &ignore_sigpipe,
                 sizeof(ignore_sigpipe)) != 0) {
    return {};
  }
  if (HANDLE_EINTR(connect(socket.get(),
                           reinterpret_cast<const sockaddr*>(&address),
                           sizeof(address))) != 0) {
    if (connect_error) {
      *connect_error = errno;
    }
    return {};
  }
  return socket;
}

bool RemoveStaleSocket(const base::FilePath& path) {
  struct stat info = {};
  if (HANDLE_EINTR(lstat(path.value().c_str(), &info)) != 0) {
    return errno == ENOENT;
  }
  // A live peer, including one not owned by this process, is not removed.
  int connect_error = 0;
  if (!S_ISSOCK(info.st_mode) || info.st_uid != geteuid() ||
      Connect(path, &connect_error).is_valid() ||
      connect_error != ECONNREFUSED) {
    return false;
  }
  return HANDLE_EINTR(unlink(path.value().c_str())) == 0;
}

internal::CuaChildState WaitForOwnedChild(base::ProcessId pid,
                                         base::TimeTicks deadline) {
  for (;;) {
    int status = 0;
    const auto result = HANDLE_EINTR(waitpid(pid, &status, WNOHANG));
    const auto state = internal::ClassifyCuaChildWait(pid, result, status);
    const auto remaining = deadline - base::TimeTicks::Now();
    if (state != internal::CuaChildState::kRunning ||
        !remaining.is_positive()) {
      return state;
    }
    base::PlatformThread::Sleep(std::min(remaining, base::Milliseconds(20)));
  }
}

}  // namespace

internal::CuaChildState internal::ClassifyCuaChildWait(
    base::ProcessId child,
    base::ProcessId waited,
    int status) {
  if (child <= 1) {
    return CuaChildState::kUncertain;
  }
  if (waited == 0) {
    return CuaChildState::kRunning;
  }
  if (waited == child && (WIFEXITED(status) || WIFSIGNALED(status))) {
    return CuaChildState::kExited;
  }
  return CuaChildState::kUncertain;
}

PrivateCuaDaemon::PrivateCuaDaemon(
    base::ScopedFD lease,
    base::Process process,
    base::ScopedFD liveness,
    base::FilePath socket,
    ScopedCFTypeRef<SecRequirementRef> requirement,
    ScopedCFTypeRef<CFDataRef> cdhash)
    : lease_(std::move(lease)),
      process_(std::move(process)),
      liveness_(std::move(liveness)),
      socket_(std::move(socket)),
      requirement_(std::move(requirement)),
      cdhash_(std::move(cdhash)) {}

PrivateCuaDaemon::~PrivateCuaDaemon() {
  liveness_.reset();
  if (process_.IsValid() &&
      WaitForOwnedChild(process_.Pid(), base::TimeTicks::Now()) ==
          internal::CuaChildState::kRunning) {
    // This is the fallback for startup failure or browser shutdown. Normal
    // physical I/O uses StopAndWait and keeps both leases until it reaps the
    // child. An interrupted teardown leaves the durable generation fenced.
    process_.Terminate(/*exit_code=*/1, /*wait=*/false);
    base::EnsureProcessTerminated(std::move(process_));
  }
}

bool PrivateCuaDaemon::PeerMatches(int fd,
                                   base::ProcessId child,
                                   SecRequirementRef requirement,
                                   CFDataRef cdhash) {
  uid_t uid = 0;
  gid_t gid = 0;
  pid_t pid = 0;
  socklen_t length = sizeof(pid);
  if (getpeereid(fd, &uid, &gid) != 0 || uid != geteuid() ||
      getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &length) != 0 ||
      length != sizeof(pid) || pid != child) {
    return false;
  }
  audit_token_t token = {};
  length = sizeof(token);
  if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &length) != 0 ||
      length != sizeof(token)) {
    return false;
  }
  const auto token_bytes = base::byte_span_from_ref(token);
  ScopedCFTypeRef<CFDataRef> token_data(
      CFDataCreate(nullptr, token_bytes.data(), token_bytes.size()));
  if (!token_data) {
    return false;
  }
  std::array<const void*, 1> key = {kSecGuestAttributeAudit};
  std::array<const void*, 1> value = {token_data.get()};
  ScopedCFTypeRef<CFDictionaryRef> attributes(CFDictionaryCreate(
      nullptr, key.data(), value.data(), static_cast<CFIndex>(key.size()),
      &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
  ScopedCFTypeRef<SecCodeRef> guest;
  if (!attributes ||
      SecCodeCopyGuestWithAttributes(nullptr, attributes.get(),
                                     kSecCSDefaultFlags,
                                     guest.InitializeInto()) != errSecSuccess ||
      SecCodeCheckValidity(guest.get(), kSecCSNoNetworkAccess, requirement) !=
          errSecSuccess) {
    return false;
  }
  ScopedCFTypeRef<SecStaticCodeRef> image;
  if (SecCodeCopyStaticCode(guest.get(), kSecCSDefaultFlags,
                            image.InitializeInto()) != errSecSuccess) {
    return false;
  }
  const auto actual = CopyCdhash(image.get());
  return actual && CFEqual(actual.get(), cdhash);
}

base::ScopedFD PrivateCuaDaemon::ConnectVerified() const {
  if (!liveness_.is_valid()) {
    return {};
  }
  auto socket = Connect(socket_);
  if (!socket.is_valid() || !PeerMatches(socket.get(), process_.Pid(),
                                         requirement_.get(), cdhash_.get())) {
    return {};
  }
  return socket;
}

bool PrivateCuaDaemon::StopAndWait(base::TimeTicks deadline) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  liveness_.reset();
  if (!process_.IsValid()) {
    return true;
  }
  using internal::CuaChildState;
  const auto grace =
      std::min(deadline, base::TimeTicks::Now() + base::Milliseconds(250));
  const auto state = WaitForOwnedChild(process_.Pid(), grace);
  if (state == CuaChildState::kUncertain) {
    return false;
  }
  if (state == CuaChildState::kRunning) {
    if (base::TimeTicks::Now() >= deadline) {
      return false;
    }
    // The direct wait proved this PID is still our unreaped child. Only
    // this owner reaps it, so it cannot be reused before this signal.
    process_.Terminate(/*exit_code=*/1, /*wait=*/false);
    if (WaitForOwnedChild(process_.Pid(), deadline) != CuaChildState::kExited) {
      return false;
    }
  }
  process_.Close();
  return true;
}

base::expected<std::unique_ptr<PrivateCuaDaemon>, StoreError>
PrivateCuaDaemon::Start(const OwnerStore& owner,
                        const base::FilePath& staged_executable,
                        std::string_view approved_digest,
                        base::TimeTicks permit_deadline,
                        int wake_fd,
                        int cancel_fd) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const auto pinned =
      VerifyCuaArtifact(owner, staged_executable, approved_digest);
  if (!pinned) {
    return base::unexpected(pinned.error());
  }
  const auto url = base::apple::FilePathToCFURL(pinned->artifact);
  ScopedCFTypeRef<SecStaticCodeRef> code;
  ScopedCFTypeRef<SecRequirementRef> requirement;
  constexpr SecCSFlags kValidationFlags =
      static_cast<SecCSFlags>(kSecCSStrictValidate) |
      static_cast<SecCSFlags>(kSecCSNoNetworkAccess);
  if (!url ||
      SecStaticCodeCreateWithPath(url.get(), kSecCSDefaultFlags,
                                  code.InitializeInto()) != errSecSuccess ||
      SecStaticCodeCheckValidity(code.get(), kValidationFlags, nullptr) !=
          errSecSuccess ||
      SecCodeCopyDesignatedRequirement(code.get(), kSecCSDefaultFlags,
                                       requirement.InitializeInto()) !=
          errSecSuccess) {
    return base::unexpected(StoreError::kInvalid);
  }
  auto cdhash = CopyCdhash(code.get());
  if (!cdhash) {
    return base::unexpected(StoreError::kInvalid);
  }
  auto dir = owner.app_data().OpenPrivateChild(kPrivateRun, /*create=*/true);
  if (!dir) {
    return base::unexpected(dir.error());
  }
  const auto directory = dir->CanonicalPath();
  if (!directory) {
    return base::unexpected(directory.error());
  }
  const auto socket_path = directory->AppendASCII(kSocket);
  const auto pid_file = directory->AppendASCII(kPidFile);
  sockaddr_un address = {};
  auto lease = owner.HoldLease();
  if (!lease.is_valid() || !AddressFor(socket_path, address) ||
      !RemoveStaleSocket(socket_path)) {
    return base::unexpected(StoreError::kUnavailable);
  }

  const auto started_at = base::TimeTicks::Now();
  const auto command = os::BrowserAccessibilityControl().EmbeddedDriverCommand(
      pinned->executable, socket_path, pid_file);
  if (!command) {
    return base::unexpected(StoreError::kUnavailable);
  }
  const auto end =
      std::min(permit_deadline, started_at + command->timeout);
  std::array<pollfd, 2> wake = {{{wake_fd, POLLIN, 0}, {cancel_fd, POLLIN, 0}}};
  if (base::TimeTicks::Now() >= end ||
      HANDLE_EINTR(poll(wake.data(), wake.size(), 0)) != 0) {
    return base::unexpected(StoreError::kUnavailable);
  }
  base::ScopedFD read_end;
  base::ScopedFD write_end;
  base::ScopedFD discard(HANDLE_EINTR(open("/dev/null", O_RDWR | O_CLOEXEC)));
  if (!discard.is_valid() || !base::CreatePipe(&read_end, &write_end) ||
      !base::SetCloseOnExec(write_end.get())) {
    return base::unexpected(StoreError::kUnavailable);
  }
  base::LaunchOptions launch;
  launch.clear_environment = true;
  launch.environment = {
      {"LANG", "C"},
      {"LC_ALL", "C"},
      {"CUA_DRIVER_RS_TELEMETRY_ENABLED", "0"},
      {"CUA_DRIVER_EMBEDDED", "1"},
      {"CUA_DRIVER_PARENT_LIVENESS_STDIN", "1"},
  };
  launch.fds_to_remap = {{read_end.get(), STDIN_FILENO},
                         {discard.get(), STDOUT_FILENO},
                         {discard.get(), STDERR_FILENO}};
  auto process = base::LaunchProcess(command->argv, launch);
  if (!process.IsValid()) {
    return base::unexpected(StoreError::kUnavailable);
  }
  read_end.reset();
  auto daemon = std::unique_ptr<PrivateCuaDaemon>(new PrivateCuaDaemon(
      std::move(lease), std::move(process), std::move(write_end), socket_path,
      std::move(requirement), std::move(cdhash)));
  while (base::TimeTicks::Now() < end) {
    if (HANDLE_EINTR(poll(wake.data(), wake.size(), 0)) != 0) {
      break;
    }
    if (daemon->ConnectVerified().is_valid()) {
      return base::ok(std::move(daemon));
    }
    const auto remaining = end - base::TimeTicks::Now();
    if (!remaining.is_positive()) {
      break;
    }
    const auto delay = std::min(remaining, kReadyInterval);
    if (HANDLE_EINTR(poll(
            wake.data(), wake.size(),
            static_cast<int>(delay.InMillisecondsRoundedUp()))) != 0) {
      break;
    }
  }
  return base::unexpected(StoreError::kUnavailable);
}

}  // namespace magican::apps_owner
