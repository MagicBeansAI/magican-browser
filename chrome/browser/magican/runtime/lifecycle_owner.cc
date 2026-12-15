// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/runtime/lifecycle_owner.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <utility>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "base/threading/scoped_blocking_call.h"
#include "chrome/browser/magican/common/private_run_dir.h"
#include "url/gurl.h"

namespace magican::runtime {
namespace {

// `browser\r\n` is 9 bytes. Anything longer is not the marker.
constexpr size_t kMaxMarkerBytes = 16;

bool OwnershipEnforced(
    int fd,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  struct statfs volume = {};
  return stat_volume(fd, &volume) == 0 &&
         !(volume.f_flags & MNT_IGNORE_OWNERSHIP);
}

bool OwnedAndNotShared(const struct stat& info) {
  return info.st_uid == geteuid() && (info.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

// `dir` opened as a directory, when it is absolute. Invalid otherwise.
base::ScopedFD OpenAbsoluteDirectory(const base::FilePath& dir) {
  if (dir.empty() || !dir.IsAbsolute()) {
    return base::ScopedFD();
  }
  return base::ScopedFD(HANDLE_EINTR(
      open(dir.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
}

// <parent>/run when it is a directory owned by this user without group or
// other write, not reached through a symlink, on a volume that enforces
// ownership. Invalid otherwise.
base::ScopedFD OpenRunIn(
    int parent,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedFD run(HANDLE_EINTR(
      openat(parent, "run", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)));
  struct stat run_info = {};
  if (!run.is_valid() || fstat(run.get(), &run_info) != 0 ||
      !S_ISDIR(run_info.st_mode) || !OwnedAndNotShared(run_info) ||
      !OwnershipEnforced(run.get(), stat_volume)) {
    return base::ScopedFD();
  }
  return run;
}

// <support>/run, checked as OpenRunIn does.
base::ScopedFD OpenRunDirectory(
    const base::FilePath& support_dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  const base::ScopedFD support = OpenAbsoluteDirectory(support_dir);
  if (!support.is_valid()) {
    return base::ScopedFD();
  }
  return OpenRunIn(support.get(), stat_volume);
}

}  // namespace

bool MarkerNamesBrowser(std::string_view contents) {
  return contents == "browser" || contents == "browser\n" ||
         contents == "browser\r\n";
}

bool BrowserOwnsRuntimeLifecycle(
    const base::FilePath& support_dir,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!support_dir.IsAbsolute()) {
    return false;
  }
  const auto path = GetPrivateRunDirectory();
  if (!path.has_value()) {
    return false;
  }
  auto current = OpenPrivateRunDirectory(*path);
  base::ScopedFD run;
  if (current.has_value()) {
    struct stat entry = {};
    if (fstatat(current->get(), kLifecycleOwnerMarker, &entry,
                AT_SYMLINK_NOFOLLOW) == 0) {
      run = std::move(*current);
    } else if (errno != ENOENT) {
      return false;
    }
  } else if (current.error() != RunDirError::kMissing) {
    return false;
  }
  // TODO: Remove the checked legacy owner read after the cutover release.
  if (!run.is_valid()) {
    run = OpenRunDirectory(support_dir, stat_volume);
  }
  if (!run.is_valid()) {
    return false;
  }
  // O_NONBLOCK: a FIFO planted under the marker name must not hang the read.
  base::ScopedFD marker(
      HANDLE_EINTR(openat(run.get(), kLifecycleOwnerMarker,
                          O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)));
  struct stat info = {};
  if (!marker.is_valid() || fstat(marker.get(), &info) != 0 ||
      !S_ISREG(info.st_mode) || !OwnedAndNotShared(info) || info.st_size <= 0 ||
      info.st_size > static_cast<off_t>(kMaxMarkerBytes) ||
      !OwnershipEnforced(marker.get(), stat_volume)) {
    return false;
  }
  std::array<char, kMaxMarkerBytes + 1> buffer;
  const ssize_t n =
      HANDLE_EINTR(read(marker.get(), buffer.data(), buffer.size()));
  if (n != info.st_size) {
    return false;
  }
  return MarkerNamesBrowser(
      base::as_string_view(base::span(buffer).first(static_cast<size_t>(n))));
}

RunLockResult RunLockResultFor(int flock_result, int flock_errno) {
  if (flock_result == 0) {
    return RunLockResult::kTaken;
  }
  return flock_errno == EWOULDBLOCK ? RunLockResult::kHeldElsewhere
                                    : RunLockResult::kRefused;
}

bool ShouldRelay(bool browser_owns_lifecycle, RunLockResult lock) {
  return browser_owns_lifecycle && lock == RunLockResult::kTaken;
}

namespace {

// Held with an exclusive non-blocking flock in the private run directory.
RunLockResult TakeRunLock(
    const base::FilePath& run_path,
    const char* name,
    base::ScopedFD* lock,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const auto run = OpenPrivateRunDirectory(run_path, RunDirMode::kCreate);
  if (!run.has_value()) {
    return RunLockResult::kRefused;
  }
  // O_NONBLOCK: a FIFO planted under the lock's name must not hang the open.
  base::ScopedFD file(HANDLE_EINTR(
      openat(run->get(), name,
             O_RDONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600)));
  struct stat info = {};
  if (!file.is_valid() || fstat(file.get(), &info) != 0 ||
      !S_ISREG(info.st_mode) || !OwnedAndNotShared(info) ||
      !OwnershipEnforced(file.get(), stat_volume)) {
    return RunLockResult::kRefused;
  }
  const int taken = HANDLE_EINTR(flock(file.get(), LOCK_EX | LOCK_NB));
  const RunLockResult result = RunLockResultFor(taken, taken == 0 ? 0 : errno);
  if (result == RunLockResult::kTaken) {
    *lock = std::move(file);
  }
  return result;
}

}  // namespace

RunLockResult TakeHostRelayLock(
    const base::FilePath& run_path,
    base::ScopedFD* lock,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  return TakeRunLock(run_path, kHostRelayLock, lock, stat_volume);
}

RunLockResult TakeRuntimeLifecycleLease(
    const base::FilePath& run_path,
    base::ScopedFD* lease,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  return TakeRunLock(run_path, kRuntimeLifecycleLease, lease, stat_volume);
}

MutationAdmission DecideMutation(bool browser_owns_lifecycle,
                                 RunLockResult lease) {
  if (!browser_owns_lifecycle) {
    return MutationAdmission::kNotOwner;
  }
  switch (lease) {
    case RunLockResult::kTaken:
      return MutationAdmission::kRun;
    case RunLockResult::kHeldElsewhere:
      return MutationAdmission::kBusy;
    case RunLockResult::kRefused:
      return MutationAdmission::kRefused;
  }
  return MutationAdmission::kRefused;
}

std::string_view MutationRefusalText(MutationAdmission admission) {
  switch (admission) {
    case MutationAdmission::kRun:
      return std::string_view();
    case MutationAdmission::kNotOwner:
      return kNotOwnerText;
    case MutationAdmission::kBusy:
      return kBusyText;
    case MutationAdmission::kRefused:
      return kLeaseRefusedText;
  }
  return kLeaseRefusedText;
}

namespace {

std::optional<std::string> ReadPrivateRunToken(
    int run,
    const char* filename,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  // O_NONBLOCK: a FIFO planted under the token's name must not hang the read.
  base::ScopedFD file(HANDLE_EINTR(
      openat(run, filename, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)));
  struct stat info = {};
  if (!file.is_valid() || fstat(file.get(), &info) != 0 ||
      !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
      (info.st_mode & 07777) != 0600 ||
      info.st_size != static_cast<off_t>(kHostGatewayTokenLength) ||
      !OwnershipEnforced(file.get(), stat_volume)) {
    return std::nullopt;
  }
  std::array<char, kHostGatewayTokenLength + 1> buffer;
  const ssize_t n =
      HANDLE_EINTR(read(file.get(), buffer.data(), buffer.size()));
  if (n != info.st_size) {
    return std::nullopt;
  }
  std::string token(
      base::as_string_view(base::span(buffer).first(kHostGatewayTokenLength)));
  if (!IsHostGatewayToken(token)) {
    return std::nullopt;
  }
  return token;
}

}  // namespace

std::optional<std::string> ReadHostGatewayToken(
    const base::FilePath& runtime_root,
    base::FunctionRef<int(int, struct statfs*)> stat_volume) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!runtime_root.IsAbsolute()) {
    return std::nullopt;
  }
  const auto path = GetPrivateRunDirectory();
  if (!path.has_value()) {
    return std::nullopt;
  }
  auto canonical = OpenPrivateRunDirectory(*path, RunDirMode::kExisting);
  if (canonical.has_value()) {
    struct stat info = {};
    if (fstatat(canonical->get(), kHostGatewayTokenFile, &info,
                AT_SYMLINK_NOFOLLOW) == 0 ||
        errno != ENOENT) {
      return ReadPrivateRunToken(canonical->get(), kHostGatewayTokenFile,
                                 stat_volume);
    }
  } else if (canonical.error() != RunDirError::kMissing) {
    return std::nullopt;
  }
  // TODO: Remove the checked legacy token read in the release after cutover.
  const auto root = OpenAbsoluteDirectory(runtime_root);
  if (!root.is_valid() || !OwnershipEnforced(root.get(), stat_volume)) {
    return std::nullopt;
  }
  const auto legacy = OpenRunIn(root.get(), stat_volume);
  return legacy.is_valid()
             ? ReadPrivateRunToken(legacy.get(), kHostGatewayTokenFile,
                                   stat_volume)
             : std::nullopt;
}

namespace {

constexpr char kEnrollmentProofFile[] = "setup-enrollment.proof";
constexpr char kEnrollmentStatusFile[] = "setup-enrollment.status";
constexpr size_t kMaxEnrollmentMessage = 16 * 1024;
constexpr char kEnrollmentUnavailable[] =
    "Could not authenticate the local Magician enrollment socket.";

bool OwnedSocket(int dir, struct stat* info) {
  return fstatat(dir, "s", info, AT_SYMLINK_NOFOLLOW) == 0 &&
         S_ISSOCK(info->st_mode) && info->st_uid == geteuid() &&
         (info->st_mode & 07777) == 0600;
}

// A loopback refusal is the only absence evidence for a TCP listener.
int ConnectWithDeadline(int fd, const sockaddr* address, socklen_t size) {
  const int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    return errno;
  }
  if (connect(fd, address, size) != 0) {
    if (errno != EINPROGRESS) {
      return errno;
    }
    pollfd waiting{fd, POLLOUT, 0};
    if (HANDLE_EINTR(poll(&waiting, 1, 1500)) != 1) {
      return ETIMEDOUT;
    }
    int error = 0;
    socklen_t error_size = sizeof(error);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &error_size) != 0) {
      return errno;
    }
    if (error) {
      return error;
    }
  }
  return fcntl(fd, F_SETFL, flags) == 0 ? 0 : errno;
}

int ProbeLoopbackListener(const sockaddr* address, socklen_t size) {
  const base::ScopedFD fd(socket(address->sa_family, SOCK_STREAM, 0));
  if (!fd.is_valid() || fcntl(fd.get(), F_SETFD, FD_CLOEXEC) != 0) {
    return errno;
  }
  return ConnectWithDeadline(fd.get(), address, size);
}

// Credentials still carry the selected origin. If localhost only has one
// reachable family, the engine must attest that particular local listener.
// With two reachable families, both must belong to the same engine.
base::expected<std::string_view, std::string> LocalhostListener(
    std::string_view origin) {
  const GURL url(origin);
  if (url.host() != "localhost") {
    return std::string_view();
  }
  const int port = url.EffectiveIntPort();
  if (port <= 0 || port > 65535) {
    return base::unexpected(std::string(kEnrollmentUnavailable));
  }
  sockaddr_in v4 = {};
  v4.sin_len = sizeof(v4);
  v4.sin_family = AF_INET;
  v4.sin_port = htons(static_cast<uint16_t>(port));
  v4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  sockaddr_in6 v6 = {};
  v6.sin6_len = sizeof(v6);
  v6.sin6_family = AF_INET6;
  v6.sin6_port = v4.sin_port;
  v6.sin6_addr = in6addr_loopback;
  const int ipv4 =
      ProbeLoopbackListener(reinterpret_cast<const sockaddr*>(&v4), sizeof(v4));
  const int ipv6 =
      ProbeLoopbackListener(reinterpret_cast<const sockaddr*>(&v6), sizeof(v6));
  if (ipv4 == 0 && ipv6 == 0) {
    return std::string_view();
  }
  if (ipv4 == 0 && (ipv6 == ECONNREFUSED || ipv6 == EAFNOSUPPORT)) {
    return std::string_view("127.0.0.1");
  }
  if (ipv6 == 0 && (ipv4 == ECONNREFUSED || ipv4 == EAFNOSUPPORT)) {
    return std::string_view("::1");
  }
  return base::unexpected(std::string(kEnrollmentUnavailable));
}

bool ConnectEnrollmentSocket(int fd, const sockaddr_un& address) {
  if (ConnectWithDeadline(fd, reinterpret_cast<const sockaddr*>(&address),
                          sizeof(address)) != 0) {
    return false;
  }
  const timeval timeout{5, 0};
  const int no_sigpipe = 1;
  return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 &&
         setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe,
                    sizeof(no_sigpipe)) == 0 &&
         setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ==
             0 &&
         setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ==
             0;
}

bool TransferEnrollmentBytes(int fd, base::span<uint8_t> buffer, bool send) {
  while (!buffer.empty()) {
    const ssize_t count =
        send ? HANDLE_EINTR(write(fd, buffer.data(), buffer.size()))
             : HANDLE_EINTR(read(fd, buffer.data(), buffer.size()));
    if (count <= 0) {
      return false;
    }
    buffer = buffer.subspan(static_cast<size_t>(count));
  }
  return true;
}

std::optional<std::string> ExchangeEnrollmentFrame(int fd,
                                                   std::string message) {
  if (message.empty() || message.size() > kMaxEnrollmentMessage) {
    std::ranges::fill(message, '\0');
    return std::nullopt;
  }
  uint32_t size = htonl(static_cast<uint32_t>(message.size()));
  const bool sent =
      TransferEnrollmentBytes(fd, base::byte_span_from_ref(size), true) &&
      TransferEnrollmentBytes(fd, base::as_writable_byte_span(message), true);
  std::ranges::fill(message, '\0');
  if (!sent ||
      !TransferEnrollmentBytes(fd, base::byte_span_from_ref(size), false)) {
    return std::nullopt;
  }
  const auto length = ntohl(size);
  if (length == 0 || length > kMaxEnrollmentMessage) {
    return std::nullopt;
  }
  std::string response(length, '\0');
  if (!TransferEnrollmentBytes(fd, base::as_writable_byte_span(response),
                               false)) {
    std::ranges::fill(response, '\0');
    return std::nullopt;
  }
  return response;
}

std::optional<base::ScopedFD> ConnectOwnedEnrollmentSocket(
    const base::FilePath& run_path,
    const base::ScopedFD& run) {
  const base::ScopedFD dir(HANDLE_EINTR(openat(
      run.get(), "enroll", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)));
  struct stat dir_info = {};
  struct stat before = {};
  struct stat after = {};
  if (!dir.is_valid() || fstat(dir.get(), &dir_info) != 0 ||
      dir_info.st_uid != geteuid() || (dir_info.st_mode & 07777) != 0700 ||
      !OwnershipEnforced(dir.get(), &fstatfs) ||
      !OwnedSocket(dir.get(), &before)) {
    return std::nullopt;
  }
  const auto path = PrivateRunSocketPath(run_path, "enroll/s");
  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  address.sun_len = sizeof(address);
  if (!path.has_value()) {
    return std::nullopt;
  }
  base::span(address.sun_path).copy_prefix_from(base::span(path->value()));
  base::ScopedFD socket_fd(socket(AF_UNIX, SOCK_STREAM, 0));
  uid_t peer = 0;
  gid_t peer_group = 0;
  if (!socket_fd.is_valid() ||
      !ConnectEnrollmentSocket(socket_fd.get(), address) ||
      getpeereid(socket_fd.get(), &peer, &peer_group) != 0 ||
      peer != geteuid() || !OwnedSocket(dir.get(), &after) ||
      before.st_dev != after.st_dev || before.st_ino != after.st_ino) {
    return std::nullopt;
  }

  // Check the pathname reached the pinned directory as well as the socket
  // leaf. A replacement directory does not inherit the original authority.
  const auto opened = OpenAbsoluteDirectory(run_path.Append("enroll"));
  struct stat current_dir = {};
  if (!opened.is_valid() || fstat(opened.get(), &current_dir) != 0 ||
      current_dir.st_dev != dir_info.st_dev ||
      current_dir.st_ino != dir_info.st_ino) {
    return std::nullopt;
  }

  return std::optional(std::move(socket_fd));
}

base::expected<credential::LocalEnrollmentResult, std::string> SignInAt(
    const base::FilePath& run_path,
    const base::ScopedFD& run,
    const std::optional<std::string>& launch,
    std::string_view origin,
    std::string_view login_json) {
  std::string_view listener;
  auto socket_fd = ConnectOwnedEnrollmentSocket(run_path, run);
  if (!socket_fd) {
    return base::unexpected(std::string(kEnrollmentUnavailable));
  }

  if (launch) {
    const auto pinned = LocalhostListener(origin);
    if (!pinned.has_value()) {
      return base::unexpected(pinned.error());
    }
    listener = *pinned;
    base::DictValue request;
    request.Set("launch", *launch);
    request.Set("origin", origin);
    if (!listener.empty()) {
      request.Set("listener", listener);
    }
    auto probe = base::WriteJson(request);
    auto response =
        probe ? ExchangeEnrollmentFrame(socket_fd->get(), std::move(*probe))
              : std::nullopt;
    auto status =
        response ? base::JSONReader::ReadDict(*response, base::JSON_PARSE_RFC)
                 : std::nullopt;
    const std::string* state =
        status ? status->FindString("enrollment") : nullptr;
    if (state && *state == "closed") {
      // An empty listener in a localhost probe required the engine to
      // attest both families. Choose the attested IPv4 address in that case.
      if (GURL(origin).host() == "localhost" && listener.empty()) {
        listener = "127.0.0.1";
      }
      return credential::LocalEnrollmentResult{
          .reply = std::nullopt, .verified_http_host = std::string(listener)};
    }
    if (!state || *state != "open") {
      return base::unexpected(std::string(kEnrollmentUnavailable));
    }
  }

  auto proof = ReadPrivateRunToken(run.get(), kEnrollmentProofFile, &fstatfs);
  auto payload = base::JSONReader::ReadDict(login_json, base::JSON_PARSE_RFC);
  if (!proof || !payload) {
    return base::unexpected(std::string(kEnrollmentUnavailable));
  }
  payload->Set("proof", *proof);
  payload->Set("origin", origin);
  std::ranges::fill(*proof, '\0');
  auto outbound = base::WriteJson(*payload);
  std::ranges::fill(*payload->FindString("proof"), '\0');
  if (auto* password = payload->FindString("password")) {
    std::ranges::fill(*password, '\0');
  }
  auto reply =
      outbound ? ExchangeEnrollmentFrame(socket_fd->get(), std::move(*outbound))
               : std::nullopt;
  if (!reply) {
    return base::unexpected(std::string(kEnrollmentUnavailable));
  }
  return credential::LocalEnrollmentResult{.reply = std::move(reply),
                                           .verified_http_host = {}};
}

}  // namespace

base::expected<credential::LocalEnrollmentResult, std::string>
SignInOverSetupSocketAt(const base::FilePath& runtime_root,
                        const base::FilePath& run_path,
                        std::string_view origin,
                        std::string_view login_json,
                        bool verified_container) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (verified_container) {
    // The managed publish check in Settings verifies the IPv4 host route.
    return credential::LocalEnrollmentResult{.reply = std::nullopt,
                                             .verified_http_host = "127.0.0.1"};
  }
  const auto canonical = OpenPrivateRunDirectory(run_path);
  struct stat info = {};
  if (canonical.has_value()) {
    if (fstatat(canonical->get(), kEnrollmentStatusFile, &info,
                AT_SYMLINK_NOFOLLOW) == 0) {
      auto launch = ReadPrivateRunToken(canonical->get(), kEnrollmentStatusFile,
                                        &fstatfs);
      if (!launch) {
        return base::unexpected(std::string(kEnrollmentUnavailable));
      }
      return SignInAt(run_path, *canonical, launch, origin, login_json);
    }
    if (errno != ENOENT ||
        fstatat(canonical->get(), kEnrollmentProofFile, &info,
                AT_SYMLINK_NOFOLLOW) == 0 ||
        errno != ENOENT) {
      return base::unexpected(std::string(kEnrollmentUnavailable));
    }
    const base::ScopedFD enrollment(
        openat(canonical->get(), "enroll",
               O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (enrollment.is_valid()) {
      if (fstatat(enrollment.get(), "s", &info, AT_SYMLINK_NOFOLLOW) == 0 ||
          errno != ENOENT) {
        return base::unexpected(std::string(kEnrollmentUnavailable));
      }
    } else if (errno != ENOENT) {
      return base::unexpected(std::string(kEnrollmentUnavailable));
    }
  } else if (canonical.error() != RunDirError::kMissing) {
    return base::unexpected(std::string(kEnrollmentUnavailable));
  }

  // TODO: Remove the checked legacy enrollment read after the cutover release.
  const base::ScopedFD root = OpenAbsoluteDirectory(runtime_root);
  if (!root.is_valid()) {
    return base::unexpected(std::string(kEnrollmentUnavailable));
  }
  if (fstatat(root.get(), "run", &info, AT_SYMLINK_NOFOLLOW) != 0 &&
      errno == ENOENT) {
    return credential::LocalEnrollmentResult();
  }
  const base::ScopedFD run = OpenRunIn(root.get(), &fstatfs);
  if (!run.is_valid()) {
    return base::unexpected(std::string(kEnrollmentUnavailable));
  }
  if (fstatat(run.get(), kEnrollmentProofFile, &info, AT_SYMLINK_NOFOLLOW) !=
      0) {
    if (errno == ENOENT) {
      return credential::LocalEnrollmentResult();
    }
    return base::unexpected(std::string(kEnrollmentUnavailable));
  }
  return SignInAt(runtime_root.Append("run"), run, std::nullopt, origin,
                  login_json);
}

base::expected<credential::LocalEnrollmentResult, std::string>
SignInOverSetupSocket(const base::FilePath& runtime_root,
                      std::string_view origin,
                      std::string_view login_json,
                      bool verified_container) {
  return SignInOverSetupSocketAt(
      runtime_root, GetPrivateRunDirectory().value_or(base::FilePath()), origin,
      login_json, verified_container);
}

std::optional<MacSpendFrameReply> ExchangeMacSpendFrame(
    std::string_view origin,
    std::string_view bearer,
    base::DictValue operation,
    std::optional<std::string_view> expected_launch,
    base::FunctionRef<bool(int)> verify_peer,
    base::FunctionRef<bool()> current,
    std::optional<int> payment_review_version) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const auto run_path = GetPrivateRunDirectory();
  if (!run_path || bearer.empty() || bearer.size() > 2048 || !current()) {
    return std::nullopt;
  }
  auto run = OpenPrivateRunDirectory(*run_path);
  if (!run.has_value()) {
    return std::nullopt;
  }
  auto launch =
      ReadPrivateRunToken(run->get(), kEnrollmentStatusFile, &fstatfs);
  if (!launch || (expected_launch && *launch != *expected_launch)) {
    return std::nullopt;
  }
  auto socket = ConnectOwnedEnrollmentSocket(*run_path, *run);
  if (!socket || !verify_peer(socket->get()) || !current()) {
    return std::nullopt;
  }
  base::DictValue payload;
  payload.Set("launch", *launch);
  payload.Set("origin", origin);
  payload.Set("bearer", bearer);
  payload.Set("mac_spend", std::move(operation));
  if (payment_review_version) {
    payload.Set("payment_review_version", *payment_review_version);
  }
  auto encoded = base::WriteJson(payload);
  std::ranges::fill(*payload.FindString("bearer"), '\0');
  if (!encoded || !current()) {
    if (encoded) {
      std::ranges::fill(*encoded, '\0');
    }
    return std::nullopt;
  }
  auto response = ExchangeEnrollmentFrame(socket->get(), std::move(*encoded));
  auto value = response
                   ? base::JSONReader::ReadDict(*response, base::JSON_PARSE_RFC)
                   : std::nullopt;
  if (!value) {
    return std::nullopt;
  }
  return MacSpendFrameReply{std::move(*launch), std::move(*value)};
}

bool IsHostGatewayToken(std::string_view token) {
  return token.size() == kHostGatewayTokenLength &&
         std::ranges::all_of(token, [](char c) { return base::IsHexDigit(c); });
}

}  // namespace magican::runtime
