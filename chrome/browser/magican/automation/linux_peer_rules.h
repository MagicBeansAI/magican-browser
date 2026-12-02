// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_AUTOMATION_LINUX_PEER_RULES_H_
#define CHROME_BROWSER_MAGICAN_AUTOMATION_LINUX_PEER_RULES_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The pure rules of the Linux browser.sock peer check (P5-headless S2,
// plans/work/out/design-C2-p5-headless-shell.md §2.4). Linux has no code
// signatures, so a peer is admitted when its running executable is the very
// file (device and inode) of an admitted binary that only root can change.
// The syscalls live in peer_verifier_linux.cc; everything here is
// platform-neutral so it is unit-tested on every desktop platform.
namespace magican::automation::linux_peer {

// An admitted binary and the signing identifier it stands for. The
// identifiers are client_identity.cc's, so MayClaimClient applies unchanged.
struct AdmittedBinary {
  std::string_view path;
  std::string_view signing_identifier;
};

// Fixed at build time: a launcher's flags or environment cannot widen it.
// The server image installs both root-owned (Dockerfile, P5-headless S4).
inline constexpr auto kAdmittedBinaries = std::to_array<AdmittedBinary>({
    {"/opt/magician/bin/magician", "com.magicbeans.magician"},
    {"/opt/magician/bin/agent-browser", "ai.magicbeans.magican.agent-browser"},
});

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
// `executable`. `trusted_ids[i]` is kAdmittedBinaries[i]'s identity, or
// std::nullopt when that binary is missing or fails IsTrustedNode.
std::optional<std::string_view> MatchAdmitted(
    const FileId& executable,
    const std::vector<std::optional<FileId>>& trusted_ids);

}  // namespace magican::automation::linux_peer

#endif  // CHROME_BROWSER_MAGICAN_AUTOMATION_LINUX_PEER_RULES_H_
