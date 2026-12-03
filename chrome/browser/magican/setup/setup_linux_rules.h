// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_SETUP_SETUP_LINUX_RULES_H_
#define CHROME_BROWSER_MAGICAN_SETUP_SETUP_LINUX_RULES_H_

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "chrome/browser/magican/os/permission_status.h"

// The Linux setup checklist's rows and the logic that needs no UI (P7-linux
// L14, plans/work/out/design-C1impl-p7-linux.md §1 and C1's 4 Dec approval).
// Linux has no per-app grants and no System Settings pane, so a row is a
// session-wide switch, a service that is there or not, or a plain reading.
// Everything here is pure and unit-tested.
namespace magican::setup {

enum class LinuxRowSource {
  // The OS seam's PermissionStatus for `kind`.
  kPermission,
  // Whether the Secret Service (org.freedesktop.secrets) is on the bus.
  kCredentialStore,
  // Whether Magician's cua-driver is installed.
  kCuaDriver,
  // Whether Magican starts when the user logs in (an XDG autostart entry).
  // Its action toggles it, on an explicit click.
  kLoginItem,
};

struct LinuxRow {
  // The row id the checklist page keys on. Where a macOS row means the same
  // thing, the id is the same.
  std::string_view id;
  LinuxRowSource source;
  // Used by kPermission rows.
  os::PermissionKind kind;
  // Whether the row's action asks the OS for the grant (an explicit click:
  // the checklist consumes the page's user activation first).
  bool request;
  // What the row says about itself, shown beside it. Where an action changes
  // more than Magican, it says so here and in the reply to the click.
  std::string_view note;
};

// The rows, in the order the checklist lists them. Linux has no Full Disk
// Access, speech recognition or Messages automation, so those rows do not
// exist. Push-to-talk comes with voice (L16), which is deferred.
base::span<const LinuxRow> LinuxRows();
const LinuxRow* FindLinuxRow(std::string_view id);

// The Accessibility row. Clicking it flips the desktop session's
// org.a11y.Status.IsEnabled: every app that supports accessibility starts
// exposing its interface, not only Magican's. C1 approved this only on an
// explicit click and only with this text.
inline constexpr char kAccessibilityRowId[] = "browser_accessibility";
inline constexpr char kAccessibilityNote[] =
    "Turning this on enables accessibility for your whole desktop session, "
    "not only Magican: every app that supports it starts exposing its "
    "interface to assistive tools. It stays on until you turn it off in your "
    "desktop's accessibility settings. Magican turns it on only when you "
    "click the button.";
// The reply after the click, said as it happened.
inline constexpr char kAccessibilityEnabledMessage[] =
    "Accessibility is now on for your whole desktop session.";
inline constexpr char kAccessibilityFailedMessage[] =
    "Could not turn on accessibility for the desktop session.";

// The start-at-login row's messages, said as it happened. The entry runs the
// browser with no window, so it needs a tray to be of use.
inline constexpr char kLoginItemOnMessage[] =
    "Magican will start in the background when you log in.";
inline constexpr char kLoginItemOffMessage[] =
    "Magican will no longer start when you log in.";
inline constexpr char kLoginItemFailedMessage[] =
    "Could not change whether Magican starts when you log in.";

// Pure: the word for the autostart read. A failed read is "unknown".
std::string LoginItemWord(std::optional<bool> enabled);

// Which secret-store state counts as "granted". Pure mapping from the bus
// answers (os::BusNameState is Linux-only, so the three answers come in as
// plain flags): owned or activatable is reachable and "granted"; absent is
// "missing"; no bus (or no answer) is "unknown".
std::string CredentialStoreWord(bool bus_known, bool owned, bool activatable);

// The directories searched for cua-driver, in order: ~/.local/bin, then the
// PATH entries, then /usr/local/bin and /usr/bin. `home` and `path_env` may
// be empty. Duplicates are dropped.
std::vector<base::FilePath> CuaDriverDirectories(const base::FilePath& home,
                                                 std::string_view path_env);

// "granted" when some directory holds an executable named cua-driver, else
// "missing". `is_executable` is the file check, injected for tests.
std::string CuaDriverWord(
    base::span<const base::FilePath> directories,
    const std::function<bool(const base::FilePath&)>& is_executable);

}  // namespace magican::setup

#endif  // CHROME_BROWSER_MAGICAN_SETUP_SETUP_LINUX_RULES_H_
