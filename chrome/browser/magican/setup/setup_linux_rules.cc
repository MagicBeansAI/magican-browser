// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/magican/setup/setup_linux_rules.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

#include "base/strings/string_split.h"

namespace magican::setup {

namespace {

// `kind` is read only for kPermission rows; the other rows carry a placeholder.
constexpr auto kRows = std::to_array<LinuxRow>({
    {kAccessibilityRowId, LinuxRowSource::kPermission,
     os::PermissionKind::kAccessibility, /*request=*/true, kAccessibilityNote},
    {"browser_screen_recording", LinuxRowSource::kPermission,
     os::PermissionKind::kScreenRecording, /*request=*/true,
     "Under X11 there is nothing to grant. Under Wayland your desktop shows "
     "its own screen-share picker once, and Magican keeps the choice."},
    {"browser_input_monitoring", LinuxRowSource::kPermission,
     os::PermissionKind::kInputMonitoring, /*request=*/false,
     "Available under X11. Wayland does not let any app watch keys "
     "system-wide, so it shows as not verified there."},
    {"browser_microphone", LinuxRowSource::kPermission,
     os::PermissionKind::kMicrophone, /*request=*/false,
     "Linux has no per-app microphone switch. This shows whether your audio "
     "server is reachable."},
    {"browser_credential_store", LinuxRowSource::kCredentialStore,
     os::PermissionKind::kMicrophone, /*request=*/false,
     "Needs a desktop keyring that offers the Secret Service: GNOME Keyring, "
     "KDE Wallet with its Secret Service, or KeePassXC."},
    {"cua_driver", LinuxRowSource::kCuaDriver,
     os::PermissionKind::kMicrophone, /*request=*/false,
     "Magician's cua-driver drives other apps through accessibility. This "
     "shows whether it is installed."},
    {"browser_login_item", LinuxRowSource::kLoginItem,
     os::PermissionKind::kMicrophone, /*request=*/false,
     "Starts Magican in the background when you log in, so its tray item and "
     "approval notifications are there. It needs a tray: without one the "
     "browser closes again at once. Click the button to turn it on or off."},
});

constexpr char kCuaDriverName[] = "cua-driver";

}  // namespace

base::span<const LinuxRow> LinuxRows() {
  return kRows;
}

const LinuxRow* FindLinuxRow(std::string_view id) {
  const auto it = std::ranges::find(kRows, id, &LinuxRow::id);
  return it == kRows.end() ? nullptr : &*it;
}

std::string LoginItemWord(std::optional<bool> enabled) {
  if (!enabled.has_value()) {
    return "unknown";
  }
  return *enabled ? "granted" : "missing";
}

std::string CredentialStoreWord(bool bus_known, bool owned, bool activatable) {
  if (!bus_known) {
    return "unknown";
  }
  return owned || activatable ? "granted" : "missing";
}

std::vector<base::FilePath> CuaDriverDirectories(const base::FilePath& home,
                                                 std::string_view path_env) {
  std::vector<base::FilePath> directories;
  const auto add = [&directories](const base::FilePath& directory) {
    if (!directory.empty() && directory.IsAbsolute() &&
        std::ranges::find(directories, directory) == directories.end()) {
      directories.push_back(directory);
    }
  };
  if (!home.empty()) {
    add(home.Append(".local").Append("bin"));
  }
  for (std::string_view entry : base::SplitStringPiece(
           path_env, ":", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    add(base::FilePath(entry));
  }
  add(base::FilePath("/usr/local/bin"));
  add(base::FilePath("/usr/bin"));
  return directories;
}

std::string CuaDriverWord(
    base::span<const base::FilePath> directories,
    const std::function<bool(const base::FilePath&)>& is_executable) {
  for (const base::FilePath& directory : directories) {
    if (is_executable(directory.Append(kCuaDriverName))) {
      return "granted";
    }
  }
  return "missing";
}

}  // namespace magican::setup
