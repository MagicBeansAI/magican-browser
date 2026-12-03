// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_COMMON_LINUX_PEER_RULES_H_
#define CHROME_BROWSER_MAGICAN_COMMON_LINUX_PEER_RULES_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"

// The pure rules of the Linux peer check, first written for browser.sock
// (P5-headless S2, plans/work/out/design-C2-p5-headless-shell.md §2.4) and
// shared since P7-linux L2 with the credential socket and the desktop
// control channel. Linux has no code signatures, so a peer is admitted when
// its running executable is the very file (device and inode) of an admitted
// binary that only root can change. The syscalls live in
// linux_peer_verifier.cc; everything here is platform-neutral so it is
// unit-tested on every desktop platform.
namespace magican::linux_peer {

// An admitted binary and the signing identifier it stands for. Each socket
// owner lists its own admitted binaries, fixed at build time, so a
// launcher's flags or environment cannot widen them. The views must refer
// to static storage.
struct AdmittedBinary {
  std::string_view path;
  std::string_view signing_identifier;
};

// The binaries Magician's root-owned package installs (the server image's
// Dockerfile, P5-headless S4, and the desktop deb/rpm, P7-linux L15). The
// identifiers are automation client_identity.cc's, so MayClaimClient
// applies unchanged on browser.sock.
inline constexpr AdmittedBinary kMagicianBinary = {
    "/opt/magician/bin/magician", "com.magicbeans.magician"};
inline constexpr AdmittedBinary kAgentBrowserBinary = {
    "/opt/magician/bin/agent-browser", "ai.magicbeans.magican.agent-browser"};

// What lstat(2) said about one path component.
struct NodeInfo {
  uint32_t uid = 0;
  // Permission bits only (st_mode & 07777).
  uint32_t permissions = 0;
  bool is_directory = false;
  bool is_regular_file = false;
  bool is_symlink = false;
};

// A file's identity: the device and inode stat(2) reports.
struct FileId {
  uint64_t device = 0;
  uint64_t inode = 0;
  friend bool operator==(const FileId&, const FileId&) = default;
};

// Whether a component of an admitted binary's path is one only root can
// change: owned by root, no group or other write bit, never a symlink. Every
// component but the last must be a directory; the last a regular file.
bool IsTrustedNode(const NodeInfo& node, bool is_last);

// "/", then every longer prefix of `path`, ending with `path` itself:
// "/opt/magician/bin/magician" gives "/", "/opt", "/opt/magician",
// "/opt/magician/bin", "/opt/magician/bin/magician". Empty unless `path` is
// absolute and normalized (no empty, "." or ".." component, no trailing
// slash), so nothing is ever resolved on the way.
std::vector<std::string> PathPrefixes(std::string_view path);

// A tripwire, not a boundary: whether a NUL-separated environment block (as
// /proc/<pid>/environ holds it) sets a dynamic loader override that would
// run foreign code inside an admitted binary. A process can rewrite that
// block after exec, so this only stops a naive launch; the boundary is the
// uid check plus the 0700 socket directory.
bool EnvironHasLoaderOverride(std::string_view block);

// Whether /proc/sys/kernel/yama/ptrace_scope's `contents` restrict ptrace:
// 1 (descendants only), 2 (admin only) or 3 (none), with an optional
// trailing newline. 0, anything else, or junk is not restricted.
bool PtraceScopeIsRestricted(std::string_view contents);

// The signing identifier of the admitted binary whose identity is
// `executable`. `trusted_ids[i]` is `admitted[i]`'s identity, or
// std::nullopt when that binary is missing or fails IsTrustedNode.
std::optional<std::string_view> MatchAdmitted(
    const FileId& executable,
    base::span<const AdmittedBinary> admitted,
    const std::vector<std::optional<FileId>>& trusted_ids);

// What /proc said about one process, beyond its executable: whether it
// shares this browser's mount and user namespaces (std::nullopt when a
// namespace link could not be read) and its environment block (std::nullopt
// when /proc/<pid>/environ could not be read or was too large).
struct ProcessFacts {
  std::optional<bool> same_mount_namespace;
  std::optional<bool> same_user_namespace;
  std::optional<std::string> environ_block;
};

enum class ProcessVerdict {
  kAdmitted,
  // A namespace link could not be read: identity is inconclusive.
  kNoNamespace,
  // Another mount or user namespace (an app jail, or one that could repoint
  // /proc/<pid>/exe).
  kOtherNamespace,
  // A dynamic loader override is set, or the environment could not be read
  // (inconclusive, so refused as if it were set).
  kLoaderOverride,
};

// The pid in a pidfd's /proc/self/fdinfo/<fd> ("Pid:\t<n>" line), or
// std::nullopt when absent, malformed, -1 (the process has exited) or 0
// (it is in a pid namespace this process cannot see).
std::optional<int> PidFromFdinfo(std::string_view contents);

// The process checks every Linux peer admission applies after the executable
// check, in this order. Fails closed: anything unread is not admitted.
ProcessVerdict EvaluateProcess(const ProcessFacts& facts);

}  // namespace magican::linux_peer

#endif  // CHROME_BROWSER_MAGICAN_COMMON_LINUX_PEER_RULES_H_
