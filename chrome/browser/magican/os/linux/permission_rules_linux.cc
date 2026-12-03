// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/os/linux/permission_rules_linux.h"

#include <string_view>

#include "base/strings/string_split.h"
#include "base/types/expected.h"

namespace magican::os {

namespace {

// An absolute runtime directory, or empty.
base::FilePath RuntimeDir(const std::optional<std::string>& runtime_dir) {
  if (!runtime_dir || runtime_dir->empty()) {
    return base::FilePath();
  }
  base::FilePath dir(*runtime_dir);
  return dir.IsAbsolute() ? dir : base::FilePath();
}

void AddAbsolute(std::vector<base::FilePath>& out, std::string_view path) {
  base::FilePath candidate{std::string(path)};
  if (!path.empty() && candidate.IsAbsolute()) {
    out.push_back(std::move(candidate));
  }
}

}  // namespace

PermissionGrant A11yGrantFor(bool bus_owned, std::optional<bool> is_enabled) {
  if (!bus_owned || !is_enabled) {
    return PermissionGrant::kUnknown;
  }
  return *is_enabled ? PermissionGrant::kGranted : PermissionGrant::kMissing;
}

PermissionGrant ScreenRecordingGrantFor(DisplaySession session,
                                        bool x11_display_open,
                                        bool restore_token_held) {
  switch (session) {
    case DisplaySession::kX11:
      return x11_display_open ? PermissionGrant::kGranted
                              : PermissionGrant::kUnknown;
    case DisplaySession::kWayland:
      return restore_token_held ? PermissionGrant::kGranted
                                : PermissionGrant::kUnknown;
    case DisplaySession::kOther:
      return PermissionGrant::kUnknown;
  }
  return PermissionGrant::kUnknown;
}

OsResult<PermissionGrant> InputMonitoringFor(DisplaySession session,
                                             std::optional<bool> xinput2) {
  switch (session) {
    case DisplaySession::kWayland:
      return base::unexpected(OsFailure{OsError::kUnsupported, {}});
    case DisplaySession::kX11:
      if (!xinput2) {
        return PermissionGrant::kUnknown;
      }
      return *xinput2 ? PermissionGrant::kGranted : PermissionGrant::kMissing;
    case DisplaySession::kOther:
      return PermissionGrant::kUnknown;
  }
  return PermissionGrant::kUnknown;
}

std::vector<base::FilePath> AudioSocketCandidates(
    const std::optional<std::string>& runtime_dir,
    const std::optional<std::string>& pulse_server,
    const std::optional<std::string>& pipewire_remote) {
  const base::FilePath runtime = RuntimeDir(runtime_dir);
  std::vector<base::FilePath> out;

  // PipeWire: an absolute socket path, or a socket name in the runtime dir.
  if (pipewire_remote && !pipewire_remote->empty()) {
    if (pipewire_remote->front() == '/') {
      AddAbsolute(out, *pipewire_remote);
    } else if (pipewire_remote->find('/') == std::string::npos &&
               *pipewire_remote != "." && *pipewire_remote != ".." &&
               !runtime.empty()) {
      out.push_back(runtime.Append(*pipewire_remote));
    }
  } else if (!runtime.empty()) {
    out.push_back(runtime.Append("pipewire-0"));
  }

  // PulseAudio (or pipewire-pulse): only local unix sockets count.
  bool pulse_named = false;
  if (pulse_server && !pulse_server->empty()) {
    for (std::string_view entry :
         base::SplitStringPiece(*pulse_server, " ", base::TRIM_WHITESPACE,
                                base::SPLIT_WANT_NONEMPTY)) {
      pulse_named = true;
      if (entry.starts_with("unix:")) {
        entry.remove_prefix(5);
      }
      AddAbsolute(out, entry);
    }
  }
  if (!pulse_named && !runtime.empty()) {
    out.push_back(runtime.Append("pulse").Append("native"));
  }
  return out;
}

std::vector<base::FilePath> CuaDriverCandidates(
    const std::optional<std::string>& explicit_path,
    const std::optional<std::string>& path_var,
    const base::FilePath& home) {
  constexpr char kDriverName[] = "cua-driver";
  std::vector<base::FilePath> out;
  if (explicit_path && !explicit_path->empty()) {
    out.emplace_back(*explicit_path);
  }
  if (path_var) {
    for (std::string_view entry : base::SplitStringPiece(
             *path_var, ":", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL)) {
      // An empty PATH entry is the current directory, as in a shell.
      out.push_back(base::FilePath(std::string(entry)).Append(kDriverName));
    }
  }
  if (home.IsAbsolute()) {
    out.push_back(home.Append(".local").Append("bin").Append(kDriverName));
  }
  return out;
}

}  // namespace magican::os
