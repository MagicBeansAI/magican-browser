// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The Linux peer check (P5-headless S2,
// plans/work/out/design-C2-p5-headless-shell.md §2.4), first written for
// browser.sock and shared since P7-linux L2. The uid check (here, and
// automation_server.cc PeerIsOwner for browser.sock) and the 0700 socket
// directory remain the boundary. On top of them, a peer is admitted only
// while its running executable is the very file of an admitted binary that
// only root can change (linux_peer_rules.h), and while it shares the
// browser's mount and user namespaces, because other processes of the same
// uid, such as the app jail's, are not Magician's clients.
//
// Linux has nothing like the macOS audit token's exec generation, and
// admitted clients must stay dumpable for these /proc reads. So a same-uid
// process in the browser's own namespaces can pass this check (connect, then
// exec an admitted binary; or trace a child that runs one), and with Yama
// ptrace_scope 0 any same-uid process could take a verified connection from
// Magician itself (pidfd_getfd). Hence:
//  - the socket stays off unless Yama ptrace_scope >= 1;
//  - what a passing peer gains is bounded by each socket's own policy: on
//    browser.sock the control role comes only over the supervisor's channel
//    (automation_service.h kControlFdSwitch), and every hello needs a token
//    Magician minted;
//  - any same-uid process in these namespaces can read <data_root>, profile
//    included, and can ask the session's unlocked Secret Service for any
//    item, so the residual grants nothing it lacks; Magician keeps
//    repository code out of them (its headless gate).
// Opus r1 (out/swap-Opus-p5-linux-peer-r1.md) and X3 r1.

#include "chrome/browser/magican/common/linux_peer_verifier.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/logging.h"
#include "base/memory/ptr_util.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "chrome/browser/magican/common/linux_peer_rules.h"

// Older kernel and libc headers lack these. The values hold on x86-64 and
// arm64, the server targets (the syscall numbers are from the unified table;
// SO_PEERPIDFD differs on a few other architectures).
#ifndef SO_PEERPIDFD
#define SO_PEERPIDFD 77
#endif
#ifndef __NR_pidfd_send_signal
#define __NR_pidfd_send_signal 424
#endif

namespace magican::linux_peer {

namespace {

// /proc/<pid>/environ is read up to this size; a larger block is refused.
constexpr size_t kMaxEnvironBytes = 1 << 20;

struct Node {
  NodeInfo info;
  FileId id;
};

std::optional<Node> Lstat(const std::string& path) {
  struct stat info = {};
  if (lstat(path.c_str(), &info) != 0) {
    return std::nullopt;
  }
  Node node;
  node.info.uid = info.st_uid;
  node.info.permissions = info.st_mode & 07777;
  node.info.is_directory = S_ISDIR(info.st_mode);
  node.info.is_regular_file = S_ISREG(info.st_mode);
  node.info.is_symlink = S_ISLNK(info.st_mode);
  node.id = {static_cast<uint64_t>(info.st_dev),
             static_cast<uint64_t>(info.st_ino)};
  return node;
}

// A pidfd for the peer (SO_PEERPIDFD, Linux 6.5): the process that called
// connect(), or listen() when this end connected, even if its pid has since
// been reused. There is no fallback: pidfd_open()
// on the SO_PEERCRED pid would pin whichever process holds that pid now (X3
// r1 I1), so Verifier::Create keeps the socket off without it.
base::ScopedFD PeerPidFd(int fd) {
  int pidfd = -1;
  socklen_t length = sizeof(pidfd);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERPIDFD, &pidfd, &length) != 0 ||
      length != sizeof(pidfd) || pidfd < 0) {
    return base::ScopedFD();
  }
  return base::ScopedFD(pidfd);
}

// Whether this kernel has SO_PEERPIDFD, asked of a socket pair of our own.
bool KernelHasPeerPidFd() {
  int pair[2] = {-1, -1};
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) {
    return false;
  }
  base::ScopedFD first(pair[0]);
  base::ScopedFD second(pair[1]);
  return PeerPidFd(first.get()).is_valid();
}

// Whether the process behind `pidfd` is still running, so its pid still
// names it and what /proc/<pid> said was about the peer.
bool StillRunning(int pidfd) {
  return syscall(__NR_pidfd_send_signal, pidfd, 0, nullptr, 0) == 0;
}

// Whether the peer shares this browser's `kind` namespace ("mnt" or
// "user"). A process in another one, such as the app jail (bubblewrap always
// makes a mount namespace), could run an admitted binary after connecting,
// and one that made its own user namespace could repoint its
// /proc/<pid>/exe with PR_SET_MM; both are refused here.
// std::nullopt when either namespace link can't be read (no /proc/<pid>/ns).
std::optional<bool> SharesNamespace(const std::string& proc_dir,
                                    const char* kind) {
  struct stat ours = {};
  struct stat theirs = {};
  const std::string name = std::string("/ns/") + kind;
  if (stat(("/proc/self" + name).c_str(), &ours) != 0 ||
      stat((proc_dir + name).c_str(), &theirs) != 0) {
    return std::nullopt;
  }
  return ours.st_dev == theirs.st_dev && ours.st_ino == theirs.st_ino;
}

// The whole of a small file, or std::nullopt when it can't be read or is
// larger than `max_bytes`.
std::optional<std::string> ReadSmallFile(const std::string& path,
                                         size_t max_bytes) {
  base::ScopedFD file(
      HANDLE_EINTR(open(path.c_str(), O_RDONLY | O_CLOEXEC)));
  if (!file.is_valid()) {
    return std::nullopt;
  }
  std::string contents;
  std::array<char, 4096> buffer;
  while (true) {
    const ssize_t count =
        HANDLE_EINTR(read(file.get(), buffer.data(), buffer.size()));
    if (count < 0) {
      return std::nullopt;
    }
    if (count == 0) {
      return contents;
    }
    contents.append(base::as_string_view(
        base::span(buffer).first(static_cast<size_t>(count))));
    if (contents.size() > max_bytes) {
      return std::nullopt;
    }
  }
}

}  // namespace

// The identity of the binary at `path`, or std::nullopt when it is
// missing or any component of its path is one a non-root user could change.
// Each component is root-owned and not writable by others, so none can be
// swapped between these lstat calls without root.
std::optional<FileId> TrustedBinaryId(std::string_view path) {
  const std::vector<std::string> prefixes = PathPrefixes(path);
  if (prefixes.empty()) {
    return std::nullopt;
  }
  std::optional<Node> node;
  for (size_t i = 0; i < prefixes.size(); ++i) {
    node = Lstat(prefixes[i]);
    if (!node || !IsTrustedNode(node->info, i + 1 == prefixes.size())) {
      return std::nullopt;
    }
  }
  return node->id;
}

ProcessFacts ReadProcessFacts(const std::string& proc_dir) {
  ProcessFacts facts;
  facts.same_mount_namespace = SharesNamespace(proc_dir, "mnt");
  facts.same_user_namespace = SharesNamespace(proc_dir, "user");
  facts.environ_block = ReadSmallFile(proc_dir + "/environ", kMaxEnvironBytes);
  return facts;
}

std::optional<int> ProcessIdOfPidFd(int pidfd) {
  if (pidfd < 0) {
    return std::nullopt;
  }
  const std::optional<std::string> fdinfo =
      ReadSmallFile("/proc/self/fdinfo/" + base::NumberToString(pidfd), 4096);
  if (!fdinfo) {
    return std::nullopt;
  }
  return PidFromFdinfo(*fdinfo);
}

bool ProcessStillRunning(int pidfd) {
  return StillRunning(pidfd);
}

// static
std::unique_ptr<Verifier> Verifier::Create(
    base::span<const AdmittedBinary> admitted,
    std::string_view log_prefix) {
  // With Yama off (or scope 0), any same-uid process, a jail sharing the pid
  // namespace included, may ptrace Magician or take its verified connection
  // with pidfd_getfd (Opus r1 I1). Fail closed.
  const std::optional<std::string> ptrace_scope =
      ReadSmallFile("/proc/sys/kernel/yama/ptrace_scope", 16);
  if (!ptrace_scope || !PtraceScopeIsRestricted(*ptrace_scope)) {
    LOG(ERROR) << log_prefix
               << ": needs Yama ptrace_scope >= 1 (kernel.yama.ptrace_scope)";
    return nullptr;
  }
  if (!KernelHasPeerPidFd()) {
    LOG(ERROR) << log_prefix
               << ": this kernel has no SO_PEERPIDFD (Linux 6.5+), so a peer "
                  "can't be pinned to the process that connected";
    return nullptr;
  }
  if (admitted.empty()) {
    return nullptr;
  }
  // Every admitted binary must be in place, as design §2.4 says: with one
  // missing, its client could never connect, and Magician would wait on a
  // socket that refuses it (X3 r1 I2). Rechecked on every connection.
  for (const AdmittedBinary& binary : admitted) {
    if (!TrustedBinaryId(binary.path)) {
      LOG(ERROR) << log_prefix << ": admitted binary " << binary.path
                 << " is missing or not root-owned and read-only";
      return nullptr;
    }
  }
  // make_unique cannot call the private constructor.
  return base::WrapUnique(
      new Verifier(std::vector<AdmittedBinary>(admitted.begin(),
                                               admitted.end()),
                   std::string(log_prefix)));
}

Verifier::Verifier(std::vector<AdmittedBinary> admitted,
                   std::string log_prefix)
    : admitted_(std::move(admitted)), log_prefix_(std::move(log_prefix)) {}

Verifier::~Verifier() = default;

std::optional<std::string_view> Verifier::Check(int fd) const {
  struct ucred cred = {};
  socklen_t length = sizeof(cred);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &length) != 0 ||
      length != sizeof(cred) || cred.pid <= 0 || cred.uid != geteuid()) {
    LOG(WARNING) << log_prefix_ << ": method=peer_check code=no_peer";
    return std::nullopt;
  }
  base::ScopedFD pidfd = PeerPidFd(fd);
  if (!pidfd.is_valid() || !StillRunning(pidfd.get())) {
    LOG(WARNING) << log_prefix_ << ": method=peer_check code=peer_gone";
    return std::nullopt;
  }
  const std::string proc_dir =
      "/proc/" + base::NumberToString(static_cast<int>(cred.pid));
  // stat(2) follows the magic link to the running executable's inode,
  // whatever mount namespace the peer sees it in. It needs the peer to be
  // dumpable: an admitted client must not set PR_SET_DUMPABLE to 0.
  struct stat exe = {};
  if (stat((proc_dir + "/exe").c_str(), &exe) != 0) {
    LOG(WARNING) << log_prefix_ << ": method=peer_check code=no_exe";
    return std::nullopt;
  }
  const FileId executable{static_cast<uint64_t>(exe.st_dev),
                          static_cast<uint64_t>(exe.st_ino)};
  // Checked on every connection, not cached: an upgrade replaces the
  // binaries, and their trust must hold now.
  std::vector<std::optional<FileId>> trusted_ids;
  trusted_ids.reserve(admitted_.size());
  for (const AdmittedBinary& binary : admitted_) {
    trusted_ids.push_back(TrustedBinaryId(binary.path));
  }
  std::optional<std::string_view> identifier =
      MatchAdmitted(executable, admitted_, trusted_ids);
  if (!identifier) {
    LOG(WARNING) << log_prefix_ << ": method=peer_check code=not_admitted";
    return std::nullopt;
  }
  switch (EvaluateProcess(ReadProcessFacts(proc_dir))) {
    case ProcessVerdict::kAdmitted:
      break;
    case ProcessVerdict::kNoNamespace:
      LOG(WARNING) << log_prefix_ << ": method=peer_check code=no_ns";
      return std::nullopt;
    case ProcessVerdict::kOtherNamespace:
      LOG(WARNING) << log_prefix_
                   << ": method=peer_check code=other_namespace";
      return std::nullopt;
    case ProcessVerdict::kLoaderOverride:
      LOG(WARNING) << log_prefix_
                   << ": method=peer_check code=loader_override";
      return std::nullopt;
  }
  // The pid still names the peer, so everything read under /proc/<pid>
  // above was about it.
  if (!StillRunning(pidfd.get())) {
    LOG(WARNING) << log_prefix_ << ": method=peer_check code=peer_gone";
    return std::nullopt;
  }
  return identifier;
}

}  // namespace magican::linux_peer
