// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_RULES_LINUX_H_
#define CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_RULES_LINUX_H_

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "chrome/browser/magican/os/linux/session_linux.h"
#include "chrome/browser/magican/os/permission_status.h"

// Pure mappings behind the Linux PermissionStatus, AccessibilityControl and
// Input adapters (P7-linux L6, plans/work/out/design-C1impl-p7-linux.md §1).
// No I/O, so the unit tests run without a session.
namespace magican::os {

// AT-SPI: no a11y bus owner is kUnknown, an unreadable IsEnabled is
// kUnknown, otherwise IsEnabled decides.
PermissionGrant A11yGrantFor(bool bus_owned, std::optional<bool> is_enabled);

// Screen recording. X11 has no gate: granted once the display opens. Wayland
// is granted only while the browser holds a ScreenCast restore token from the
// setup consent; without one it is unknown, never missing, because the user
// was not asked. Any other session claims nothing.
PermissionGrant ScreenRecordingGrantFor(DisplaySession session,
                                        bool x11_display_open,
                                        bool restore_token_held);

// Listen-only input monitoring. Wayland forbids system-wide monitoring, so it
// is kUnsupported. On X11, `xinput2` is nullopt when the display does not
// open (kUnknown), else whether XInput2 >= 2.0 answered.
OsResult<PermissionGrant> InputMonitoringFor(DisplaySession session,
                                             std::optional<bool> xinput2);

// The unix sockets of the session's audio server, in probe order: the
// PipeWire remote ($PIPEWIRE_REMOTE, else $XDG_RUNTIME_DIR/pipewire-0), then
// PulseAudio ($PULSE_SERVER when it names a unix: socket, else
// $XDG_RUNTIME_DIR/pulse/native). Relative and non-unix entries are dropped.
std::vector<base::FilePath> AudioSocketCandidates(
    const std::optional<std::string>& runtime_dir,
    const std::optional<std::string>& pulse_server,
    const std::optional<std::string>& pipewire_remote);

// CuaDriver discovery in Magician's order (runtime_core::cua::driver_binary
// for Linux): $MAGICIAN_CUA_DRIVER_BIN, each $PATH entry, ~/.local/bin. The
// caller checks each candidate for an executable regular file.
std::vector<base::FilePath> CuaDriverCandidates(
    const std::optional<std::string>& explicit_path,
    const std::optional<std::string>& path_var,
    const base::FilePath& home);

}  // namespace magican::os

#endif  // CHROME_BROWSER_MAGICAN_OS_LINUX_PERMISSION_RULES_LINUX_H_
