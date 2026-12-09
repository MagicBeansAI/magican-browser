// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/helpers/socket.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <bsm/libbsm.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <string_view>
#include <utility>
#include <vector>

#include "base/apple/scoped_cftyperef.h"
#include "base/containers/span.h"
#include "base/mac/process_requirement.h"
#include "base/numerics/safe_conversions.h"
#include "base/posix/eintr_wrapper.h"
#include "base/posix/unix_domain_socket.h"
#include "chrome/browser/magican/helpers/host_speech_protocol.h"
#include "chrome/common/chrome_version.h"

namespace magican::helpers {

namespace {

std::optional<sockaddr_un> UnixAddress(const base::FilePath& path) {
  sockaddr_un address = {};
  if (!path.IsAbsolute() || path.value().size() >= sizeof(address.sun_path) ||
      path.value().find('\0') != std::string::npos) {
    return std::nullopt;
  }
  address.sun_len = sizeof(address);
  address.sun_family = AF_UNIX;
  base::span(address.sun_path)
      .first(path.value().size())
      .copy_from(base::span(path.value()));
  return address;
}

bool ConfigureSocket(int fd) {
  const int on = 1;
  return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 &&
         fcntl(fd, F_SETFL, O_NONBLOCK) == 0 &&
         setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) == 0;
}

enum class WaitResult { kReady, kTimeout, kWork, kClosed };

WaitResult Wait(int fd,
                short events,
                int cancel_fd,
                base::TimeTicks deadline,
                int work_fd = -1) {
  std::array<pollfd, 3> fds = {
      {{fd, events, 0}, {cancel_fd, POLLIN, 0}, {work_fd, POLLIN, 0}}};
  for (;;) {
    int timeout = -1;
    if (!deadline.is_max()) {
      const auto remaining = deadline - base::TimeTicks::Now();
      if (remaining <= base::TimeDelta()) {
        return WaitResult::kTimeout;
      }
      timeout = base::saturated_cast<int>(remaining.InMillisecondsRoundedUp());
    }
    const int result =
        poll(fds.data(), static_cast<nfds_t>(fds.size()), timeout);
    if (result < 0 && errno == EINTR) {
      continue;
    }
    if (result == 0) {
      return WaitResult::kTimeout;
    }
    if (result < 0 || fds[1].revents) {
      return WaitResult::kClosed;
    }
    if (fds[2].revents) {
      return WaitResult::kWork;
    }
    return (fds[0].revents & events) ? WaitResult::kReady : WaitResult::kClosed;
  }
}

auto PeerRequirement(std::string_view identifier) {
  return base::mac::ProcessRequirement::Builder()
      .Identifier(std::string(identifier))
      .SignedWithSameIdentity()
      .Build();
}

bool CheckPeer(int fd, pid_t pid, std::string_view identifier) {
  uid_t uid;
  gid_t gid;
  if (pid <= 0 || getpeereid(fd, &uid, &gid) != 0 || uid != geteuid()) {
    return false;
  }

  audit_token_t token = {};
  socklen_t length = sizeof(token);
  if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &length) != 0 ||
      length != sizeof(token) || audit_token_to_pid(token) != pid) {
    return false;
  }

  auto requirement = PeerRequirement(identifier);
  if (!requirement) {
    return false;
  }
  auto signing_requirement = requirement->AsSecRequirement();
  if (!signing_requirement) {
    return false;
  }

  base::apple::ScopedCFTypeRef<CFDataRef> token_data(CFDataCreate(
      nullptr, reinterpret_cast<const UInt8*>(&token), sizeof(token)));
  if (!token_data) {
    return false;
  }
  base::apple::ScopedCFTypeRef<CFMutableDictionaryRef> attributes(
      CFDictionaryCreateMutable(nullptr, 1, &kCFTypeDictionaryKeyCallBacks,
                                &kCFTypeDictionaryValueCallBacks));
  if (!attributes) {
    return false;
  }
  CFDictionarySetValue(attributes.get(), kSecGuestAttributeAudit,
                       token_data.get());
  base::apple::ScopedCFTypeRef<SecCodeRef> code;
  // Validate only the running peer associated with this socket audit token.
  return SecCodeCopyGuestWithAttributes(
             nullptr, attributes.get(), kSecCSDefaultFlags,
             code.InitializeInto()) == errSecSuccess &&
         SecCodeCheckValidity(code.get(), kSecCSNoNetworkAccess,
                              signing_requirement.get()) == errSecSuccess;
}

bool OwnerOnly(int fd, mode_t type, mode_t mode) {
  struct stat st = {};
  return fstat(fd, &st) == 0 && (st.st_mode & S_IFMT) == type &&
         st.st_uid == geteuid() && (st.st_mode & 0777) == mode;
}

bool CheckSpeechFile(int fd, int access, struct stat& info) {
  const int flags = fcntl(fd, F_GETFL);
  return flags >= 0 && (flags & O_ACCMODE) == access && fstat(fd, &info) == 0 &&
         (info.st_mode & S_IFMT) == S_IFREG && info.st_uid == geteuid() &&
         (info.st_mode & 0777) == 0600 && info.st_nlink == 0 &&
         fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

}  // namespace

bool HasSignedHelperPeerIdentity() {
  auto requirement = PeerRequirement(kHelperSigningId);
  return requirement && requirement->AsSecRequirement();
}

std::unique_ptr<Listener> CreateListener(std::string_view directory_name) {
  // Use the login user's directory even when browser instances disagree on
  // TMPDIR, so custom profiles still share one owner lock.
  std::array<char, PATH_MAX> temporary;
  const size_t length =
      confstr(_CS_DARWIN_USER_TEMP_DIR, temporary.data(), temporary.size());
  if (length <= 1 || length > temporary.size()) {
    return nullptr;
  }
  const base::FilePath root =
      base::FilePath(temporary.data()).AppendASCII(directory_name);
  if (mkdir(root.value().c_str(), 0700) != 0 && errno != EEXIST) {
    return nullptr;
  }
  base::ScopedFD root_fd(open(root.value().c_str(),
                              O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC));
  if (!root_fd.is_valid() || !OwnerOnly(root_fd.get(), S_IFDIR, 0700)) {
    return nullptr;
  }

  auto listener = std::make_unique<Listener>();
  listener->owner_lock.reset(openat(
      root_fd.get(), "owner", O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600));
  if (!listener->owner_lock.is_valid() ||
      !OwnerOnly(listener->owner_lock.get(), S_IFREG, 0600) ||
      flock(listener->owner_lock.get(), LOCK_EX | LOCK_NB) != 0 ||
      !listener->directory.CreateUniqueTempDirUnderPath(root, "run.")) {
    return nullptr;
  }
  listener->socket_path = listener->directory.GetPath().Append("s");
  auto address = UnixAddress(listener->socket_path);
  if (!address) {
    return nullptr;
  }
  listener->socket.reset(socket(AF_UNIX, SOCK_STREAM, 0));
  if (!listener->socket.is_valid() ||
      !ConfigureSocket(listener->socket.get()) ||
      bind(listener->socket.get(), reinterpret_cast<const sockaddr*>(&*address),
           sizeof(*address)) != 0 ||
      chmod(listener->socket_path.value().c_str(), 0600) != 0 ||
      listen(listener->socket.get(), 4) != 0) {
    return nullptr;
  }
  return listener;
}

bool ControlClosed(int control_fd) {
  pollfd control = {control_fd, POLLIN, 0};
  return HANDLE_EINTR(poll(&control, 1, 0)) != 0;
}

base::ScopedFD AcceptPeer(const Listener& listener,
                          pid_t pid,
                          int cancel_fd,
                          base::TimeTicks deadline,
                          std::string_view signing_id) {
  while (Wait(listener.socket.get(), POLLIN, cancel_fd, deadline) ==
         WaitResult::kReady) {
    base::ScopedFD peer(
        HANDLE_EINTR(accept(listener.socket.get(), nullptr, nullptr)));
    if (peer.is_valid() && ConfigureSocket(peer.get()) &&
        CheckPeer(peer.get(), pid, signing_id)) {
      return peer;
    }
  }
  return {};
}

base::ScopedFD ConnectToBrowser(const base::FilePath& path,
                                pid_t pid,
                                base::TimeTicks deadline) {
  auto address = UnixAddress(path);
  base::ScopedFD peer(socket(AF_UNIX, SOCK_STREAM, 0));
  if (!address || !peer.is_valid() || !ConfigureSocket(peer.get())) {
    return {};
  }
  if (connect(peer.get(), reinterpret_cast<const sockaddr*>(&*address),
              sizeof(*address)) != 0) {
    if (errno != EINPROGRESS ||
        Wait(peer.get(), POLLOUT, -1, deadline) != WaitResult::kReady) {
      return {};
    }
    int error;
    socklen_t size = sizeof(error);
    if (getsockopt(peer.get(), SOL_SOCKET, SO_ERROR, &error, &size) != 0 ||
        size != sizeof(error) || error != 0) {
      return {};
    }
  }
  if (!CheckPeer(peer.get(), pid, MAC_BUNDLE_IDENTIFIER_STRING)) {
    return {};
  }
  return peer;
}

bool ShareOwnerLock(int peer_fd,
                    int owner_fd,
                    int cancel_fd,
                    base::TimeTicks deadline) {
  return ShareHelperDescriptors(peer_fd, {owner_fd}, cancel_fd, deadline);
}

bool ShareHelperDescriptors(int peer_fd,
                            const std::vector<int>& descriptors,
                            int cancel_fd,
                            base::TimeTicks deadline) {
  const std::array<uint8_t, 1> marker = {'L'};
  return Wait(peer_fd, POLLOUT, cancel_fd, deadline) == WaitResult::kReady &&
         base::UnixDomainSocket::SendMsg(peer_fd, marker, descriptors);
}

base::ScopedFD ReceiveOwnerLock(int peer_fd, base::TimeTicks deadline) {
  if (Wait(peer_fd, POLLIN, -1, deadline) != WaitResult::kReady) {
    return {};
  }
  std::array<uint8_t, 1> marker;
  std::vector<base::ScopedFD> files;
  if (base::UnixDomainSocket::RecvMsg(peer_fd, marker, &files) != 1 ||
      marker[0] != 'L' || files.size() != 1 ||
      !OwnerOnly(files[0].get(), S_IFREG, 0600) ||
      fcntl(files[0].get(), F_SETFD, FD_CLOEXEC) != 0) {
    return {};
  }
  return std::move(files[0]);
}

Channel::Channel(base::ScopedFD socket, int cancel_fd)
    : socket_(std::move(socket)), cancel_fd_(cancel_fd) {}

Channel::~Channel() = default;

bool Channel::Send(const Message& message, base::TimeTicks deadline) {
  auto frame = Encode(message);
  if (!frame) {
    return false;
  }
  std::string_view remaining(*frame);
  while (!remaining.empty() && Wait(socket_.get(), POLLOUT, cancel_fd_,
                                    deadline) == WaitResult::kReady) {
    const ssize_t written = HANDLE_EINTR(
        send(socket_.get(), remaining.data(), remaining.size(), 0));
    if (written <= 0) {
      return false;
    }
    remaining.remove_prefix(static_cast<size_t>(written));
  }
  return remaining.empty();
}

std::optional<Message> Channel::Receive(base::TimeTicks deadline,
                                        bool* idle,
                                        int work_fd) {
  if (idle) {
    *idle = false;
  }
  size_t scanned = 0;
  for (;;) {
    const size_t end = pending_.find('\0', scanned);
    if (end != std::string::npos) {
      auto message = Decode(std::string_view(pending_).substr(0, end));
      pending_.erase(0, end + 1);
      return message;
    }
    if (pending_.size() > kMaxFrameBytes) {
      return std::nullopt;
    }
    const auto status =
        Wait(socket_.get(), POLLIN, cancel_fd_, deadline, work_fd);
    if (status != WaitResult::kReady) {
      if (idle) {
        *idle = status == WaitResult::kTimeout || status == WaitResult::kWork;
      }
      return std::nullopt;
    }
    std::array<char, 4096> buffer;
    const ssize_t count =
        HANDLE_EINTR(recv(socket_.get(), buffer.data(), buffer.size(), 0));
    if (count <= 0) {
      return std::nullopt;
    }
    scanned = pending_.size();
    pending_.append(buffer.data(), static_cast<size_t>(count));
  }
}

void Channel::DetachCancellation() {
  cancel_fd_ = -1;
}

bool Channel::SendSpeechFiles(int request,
                              int response,
                              base::TimeTicks deadline) {
  constexpr std::array<uint8_t, 1> kMarker = {'S'};
  return Wait(socket_.get(), POLLOUT, cancel_fd_, deadline) ==
             WaitResult::kReady &&
         base::UnixDomainSocket::SendMsg(socket_.get(), kMarker,
                                         {request, response});
}

std::optional<SpeechFiles> Channel::ReceiveSpeechFiles(
    base::TimeTicks deadline) {
  if (!pending_.empty() ||
      Wait(socket_.get(), POLLIN, cancel_fd_, deadline) != WaitResult::kReady) {
    return std::nullopt;
  }
  std::array<uint8_t, 1> marker;
  std::vector<base::ScopedFD> files;
  if (base::UnixDomainSocket::RecvMsg(socket_.get(), marker, &files) != 1 ||
      marker[0] != 'S' || files.size() != 2) {
    return std::nullopt;
  }
  struct stat request = {};
  struct stat response = {};
  if (!CheckSpeechFile(files[0].get(), O_RDONLY, request) ||
      !CheckSpeechFile(files[1].get(), O_WRONLY, response) ||
      request.st_size < 0 ||
      request.st_size > static_cast<off_t>(kMaxHostSpeechRequestBytes) ||
      response.st_size != 0 ||
      (request.st_dev == response.st_dev &&
       request.st_ino == response.st_ino)) {
    return std::nullopt;
  }
  return SpeechFiles{std::move(files[0]), std::move(files[1])};
}

}  // namespace magican::helpers
