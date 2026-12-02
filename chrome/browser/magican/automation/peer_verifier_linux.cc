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
// Residual: Linux has nothing like the macOS audit token's exec generation,
// so a same-uid process in the browser's own namespaces can still connect,
// keep the socket in a child, and exec an admitted binary to pass. The
// server runs nothing unjailed but Magician's own processes under that uid.

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <atomic>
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
#ifndef __NR_pidfd_open
#define __NR_pidfd_open 434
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

// A pidfd for the connected peer. SO_PEERPIDFD (Linux 6.5) names the process
// that called connect(), even if its pid has since been reused. Older
// kernels fall back to pidfd_open() on the SO_PEERCRED pid, which a peer
// that exited and had its pid reused before this point could pass as its
// successor: a same-uid race, logged once.
base::ScopedFD PeerPidFd(int fd, pid_t pid) {
  int pidfd = -1;
  socklen_t length = sizeof(pidfd);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERPIDFD, &pidfd, &length) == 0) {
    if (length != sizeof(pidfd) || pidfd < 0) {
      return base::ScopedFD();
    }
    return base::ScopedFD(pidfd);
  }
  // Only a kernel without the option falls back. Any other failure (EINVAL
  // once the peer has exited and been reaped) means the peer is gone: its
  // pid may already name another process.
  if (errno != ENOPROTOOPT) {
    return base::ScopedFD();
  }
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) {
    LOG(WARNING) << "magican automation: no SO_PEERPIDFD (Linux 6.5+); "
                    "pinning peers by pid";
  }
  return base::ScopedFD(
      static_cast<int>(syscall(__NR_pidfd_open, pid, 0)));
}

// Whether the process behind `pidfd` is still running, so its pid still
// names it and what /proc/<pid> said was about the peer.
bool StillRunning(int pidfd) {
  return syscall(__NR_pidfd_send_signal, pidfd, 0, nullptr, 0) == 0;
}

// Whether the peer shares this browser's `kind` namespace ("mnt" or
// "user"). A process in another one, such as the app jail (bubblewrap always
// makes a mount namespace) or a user namespace it made itself, could run an
// admitted binary after connecting, or repoint its /proc/<pid>/exe with
// PR_SET_MM, and so pass the executable check; it is refused here instead.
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

std::optional<std::string> ReadEnviron(const std::string& proc_dir) {
  base::ScopedFD file(HANDLE_EINTR(
      open((proc_dir + "/environ").c_str(), O_RDONLY | O_CLOEXEC)));
  if (!file.is_valid()) {
    return std::nullopt;
  }
  std::string block;
  std::array<char, 4096> buffer;
  while (true) {
    const ssize_t count =
        HANDLE_EINTR(read(file.get(), buffer.data(), buffer.size()));
    if (count < 0) {
      return std::nullopt;
    }
    if (count == 0) {
      return block;
    }
    block.append(base::as_string_view(
        base::span(buffer).first(static_cast<size_t>(count))));
    if (block.size() > kMaxEnvironBytes) {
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
    base::ScopedFD pidfd = PeerPidFd(fd, cred.pid);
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
    std::optional<std::string> environ_block = ReadEnviron(proc_dir);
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
  bool any_trusted = false;
  for (const linux_peer::AdmittedBinary& binary :
       linux_peer::kAdmittedBinaries) {
    if (TrustedBinaryId(binary.path)) {
      any_trusted = true;
    } else {
      LOG(WARNING) << "magican automation: admitted binary " << binary.path
                   << " is missing or not root-owned and read-only; its "
                      "client will be refused";
    }
  }
  // Nothing could ever be admitted: keep the socket off, as on an unsigned
  // macOS browser.
  if (!any_trusted) {
    return nullptr;
  }
  return std::make_unique<LinuxPeerVerifier>();
}

}  // namespace magican::automation
