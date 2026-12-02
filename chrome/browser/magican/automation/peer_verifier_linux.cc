// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The Linux peer check of browser.sock (P5-headless S2,
// plans/work/out/design-C2-p5-headless-shell.md §2.4). The uid check
// (automation_server.cc PeerIsOwner) and the 0700 socket directory remain
// the boundary. On top of them, a peer is admitted only while its running
// executable is the very file of an admitted binary that only root can
// change (linux_peer_rules.h), and while it shares the browser's mount and
// user namespaces, because other processes of the same uid, such as the app
// jail's, are not Magician's clients.
//
// Linux has nothing like the macOS audit token's exec generation, and
// admitted clients must stay dumpable for these /proc reads. So a same-uid
// process in the browser's own namespaces can pass this check (connect, then
// exec an admitted binary; or trace a child that runs one), and with Yama
// ptrace_scope 0 any same-uid process could take a verified connection from
// Magician itself (pidfd_getfd). Hence:
//  - the socket stays off unless Yama ptrace_scope >= 1;
//  - what a passing peer gains is bounded by tokens: on Linux the control
//    role comes only over the supervisor's channel (automation_service.h
//    kControlFdSwitch), and every hello here needs a token Magician minted;
//  - any same-uid process in these namespaces can read <data_root>, profile
//    included, so the residual grants nothing it lacks; Magician keeps
//    repository code out of them (its headless gate).
// Opus r1 (out/swap-Opus-p5-linux-peer-r1.md) and X3 r1.

#include <errno.h>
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
#include <vector>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/logging.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "chrome/browser/magican/automation/client_identity.h"
#include "chrome/browser/magican/automation/linux_peer_rules.h"
#include "chrome/browser/magican/automation/peer_verifier.h"

// Older kernel and libc headers lack these. The values hold on x86-64 and
// arm64, the server targets (the syscall numbers are from the unified table;
// SO_PEERPIDFD differs on a few other architectures).
#ifndef SO_PEERPIDFD
#define SO_PEERPIDFD 77
#endif
#ifndef __NR_pidfd_send_signal
#define __NR_pidfd_send_signal 424
#endif

namespace magican::automation {

namespace {

// /proc/<pid>/environ is read up to this size; a larger block is refused.
constexpr size_t kMaxEnvironBytes = 1 << 20;

struct Node {
  linux_peer::NodeInfo info;
  linux_peer::FileId id;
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

// The identity of the admitted binary at `path`, or std::nullopt when it is
// missing or any component of its path is one a non-root user could change.
// Each component is root-owned and not writable by others, so none can be
// swapped between these lstat calls without root.
std::optional<linux_peer::FileId> TrustedBinaryId(std::string_view path) {
  const std::vector<std::string> prefixes = linux_peer::PathPrefixes(path);
  if (prefixes.empty()) {
    return std::nullopt;
  }
  std::optional<Node> node;
  for (size_t i = 0; i < prefixes.size(); ++i) {
    node = Lstat(prefixes[i]);
    if (!node ||
        !linux_peer::IsTrustedNode(node->info, i + 1 == prefixes.size())) {
      return std::nullopt;
    }
  }
  return node->id;
}

// A pidfd for the process that called connect() (SO_PEERPIDFD, Linux 6.5),
// even if its pid has since been reused. There is no fallback: pidfd_open()
// on the SO_PEERCRED pid would pin whichever process holds that pid now (X3
// r1 I1), so CreateSignedPeerVerifier keeps the socket off without it.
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

class LinuxPeerVerifier : public PeerVerifier {
 public:
  std::optional<PeerIdentity> Check(int fd) const override {
    struct ucred cred = {};
    socklen_t length = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &length) != 0 ||
        length != sizeof(cred) || cred.pid <= 0 || cred.uid != geteuid()) {
      LOG(WARNING) << "magican automation: method=peer_check code=no_peer";
      return std::nullopt;
    }
    base::ScopedFD pidfd = PeerPidFd(fd);
    if (!pidfd.is_valid() || !StillRunning(pidfd.get())) {
      LOG(WARNING) << "magican automation: method=peer_check code=peer_gone";
      return std::nullopt;
    }
    const std::string proc_dir =
        "/proc/" + base::NumberToString(static_cast<int>(cred.pid));
    // stat(2) follows the magic link to the running executable's inode,
    // whatever mount namespace the peer sees it in. It needs the peer to be
    // dumpable: an admitted client must not set PR_SET_DUMPABLE to 0.
    struct stat exe = {};
    if (stat((proc_dir + "/exe").c_str(), &exe) != 0) {
      LOG(WARNING) << "magican automation: method=peer_check code=no_exe";
      return std::nullopt;
    }
    const linux_peer::FileId executable{static_cast<uint64_t>(exe.st_dev),
                                        static_cast<uint64_t>(exe.st_ino)};
    // Checked on every connection, not cached: an upgrade replaces the
    // binaries, and their trust must hold now.
    std::vector<std::optional<linux_peer::FileId>> trusted_ids;
    for (const linux_peer::AdmittedBinary& binary :
         linux_peer::kAdmittedBinaries) {
      trusted_ids.push_back(TrustedBinaryId(binary.path));
    }
    std::optional<std::string_view> identifier =
        linux_peer::MatchAdmitted(executable, trusted_ids);
    if (!identifier) {
      LOG(WARNING) << "magican automation: method=peer_check "
                      "code=not_admitted";
      return std::nullopt;
    }
    const std::optional<bool> same_mount = SharesNamespace(proc_dir, "mnt");
    const std::optional<bool> same_user = SharesNamespace(proc_dir, "user");
    if (!same_mount || !same_user) {
      LOG(WARNING) << "magican automation: method=peer_check code=no_ns";
      return std::nullopt;
    }
    if (!*same_mount || !*same_user) {
      LOG(WARNING) << "magican automation: method=peer_check "
                      "code=other_namespace";
      return std::nullopt;
    }
    std::optional<std::string> environ_block =
        ReadSmallFile(proc_dir + "/environ", kMaxEnvironBytes);
    if (!environ_block ||
        linux_peer::EnvironHasLoaderOverride(*environ_block)) {
      LOG(WARNING) << "magican automation: method=peer_check "
                      "code=loader_override";
      return std::nullopt;
    }
    // The pid still names the peer, so everything read under /proc/<pid>
    // above was about it.
    if (!StillRunning(pidfd.get())) {
      LOG(WARNING) << "magican automation: method=peer_check code=peer_gone";
      return std::nullopt;
    }
    return PeerIdentity::Verified(std::string(*identifier));
  }
};

}  // namespace

std::unique_ptr<PeerVerifier> CreateSignedPeerVerifier() {
  // With Yama off (or scope 0), any same-uid process, a jail sharing the pid
  // namespace included, may ptrace Magician or take its verified connection
  // with pidfd_getfd (Opus r1 I1). Fail closed.
  const std::optional<std::string> ptrace_scope =
      ReadSmallFile("/proc/sys/kernel/yama/ptrace_scope", 16);
  if (!ptrace_scope || !linux_peer::PtraceScopeIsRestricted(*ptrace_scope)) {
    LOG(ERROR) << "magican automation: needs Yama ptrace_scope >= 1 "
                  "(kernel.yama.ptrace_scope)";
    return nullptr;
  }
  if (!KernelHasPeerPidFd()) {
    LOG(ERROR) << "magican automation: this kernel has no SO_PEERPIDFD "
                  "(Linux 6.5+), so a peer can't be pinned to the process "
                  "that connected";
    return nullptr;
  }
  // Every admitted binary must be in place, as design §2.4 says: with one
  // missing, its client could never connect, and Magician would wait on a
  // socket that refuses it (X3 r1 I2). Rechecked on every connection.
  for (const linux_peer::AdmittedBinary& binary :
       linux_peer::kAdmittedBinaries) {
    if (!TrustedBinaryId(binary.path)) {
      LOG(ERROR) << "magican automation: admitted binary " << binary.path
                 << " is missing or not root-owned and read-only";
      return nullptr;
    }
  }
  return std::make_unique<LinuxPeerVerifier>();
}

}  // namespace magican::automation
