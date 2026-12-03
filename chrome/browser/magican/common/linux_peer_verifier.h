// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_LINUX_PEER_VERIFIER_H_
#define CHROME_BROWSER_MAGICAN_COMMON_LINUX_PEER_VERIFIER_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "chrome/browser/magican/common/linux_peer_rules.h"

namespace magican::linux_peer {

// The Linux peer check of a connected unix socket (P5-headless S2; shared
// since P7-linux L2 by browser.sock, credential.sock and the desktop
// control channel). Linux only. Immutable once created, so an accept thread
// may use it.
//
// The uid check and the socket's 0700 directory remain the boundary. On top
// of them, a peer is admitted only while its running executable is the very
// file of an admitted binary that only root can change, and while it shares
// the browser's mount and user namespaces. See linux_peer_verifier.cc for
// the residual this leaves.
//
// It works on either end of a connection: on an accepted socket it checks
// the process that called connect(); on a socket this process connected, it
// checks the process that called listen() (SO_PEERCRED and SO_PEERPIDFD
// report the listener there).
class Verifier {
 public:
  // Null when this host cannot verify peers: Yama ptrace_scope below 1, a
  // kernel without SO_PEERPIDFD (Linux 6.5), or any of `admitted` missing or
  // writable by someone other than root. The caller then keeps its socket
  // off. `admitted` is copied; its views must refer to static storage.
  // `log_prefix` starts every log line, for example "magican automation".
  static std::unique_ptr<Verifier> Create(
      base::span<const AdmittedBinary> admitted,
      std::string_view log_prefix);

  Verifier(const Verifier&) = delete;
  Verifier& operator=(const Verifier&) = delete;
  ~Verifier();

  // The signing identifier of the admitted binary the peer of `fd` runs, or
  // std::nullopt to close the connection unanswered. The peer must have this
  // process's effective uid. The returned view refers to static storage.
  std::optional<std::string_view> Check(int fd) const;

 private:
  Verifier(std::vector<AdmittedBinary> admitted, std::string log_prefix);

  const std::vector<AdmittedBinary> admitted_;
  const std::string log_prefix_;
};

// The identity of the binary at `path`, or std::nullopt when it is missing
// or any component of its path is one a non-root user could change (a
// symlink, not root-owned, or group/other writable). Linux only. Also used
// to identify the Secret Service provider (os/linux/secret_service_linux).
std::optional<FileId> TrustedBinaryId(std::string_view path);

// The namespace and environment facts of the process whose /proc directory
// is `proc_dir` ("/proc/<pid>"). The caller holds a pidfd for the process
// and confirms it is still running after, so the reads were about it.
// Linux only. Also used for Secret Service provider admission.
ProcessFacts ReadProcessFacts(const std::string& proc_dir);

// The current pid of the process behind `pidfd` (from
// /proc/self/fdinfo), or std::nullopt when it has exited, is in an unseen
// pid namespace, or the fdinfo cannot be read. The pidfd must come from the
// kernel's own binding (SO_PEERPIDFD, or a bus daemon's ProcessFD), never
// from opening a numeric pid, which can be reused first.
std::optional<int> ProcessIdOfPidFd(int pidfd);

// Whether the process behind `pidfd` is still running, so its pid still
// names it.
bool ProcessStillRunning(int pidfd);

}  // namespace magican::linux_peer

#endif  // CHROME_BROWSER_MAGICAN_COMMON_LINUX_PEER_VERIFIER_H_
