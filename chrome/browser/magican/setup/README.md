# Magican setup

The macOS route `magican://settings/setup` displays a built-in WebUI in a
regular profile. A macOS URL-open event focuses an existing checklist or
opens a single popup. The popup uses Chromium's session restore for
Relaunch & Verify. Its profile records the row and browser run ID before
restart, then reads that permission again in the restored document.
Only rows that need a relaunch offer the action. Each individual row can
be skipped and restored from the same browser profile. Verification or
skipping clears that row’s pending marker.

Build unified-ui's desktop setup entry with `npm run build:desktop-setup`.
Set the GN argument `magican_setup_assets_dir` to its
`build-desktop-setup/` directory. The three generated assets are embedded
in the browser alongside the native handler. Asset-backed builds require
G2 band 3's `CreateMacTccStatus()->Read()`. The setup route works
independently of the local UI server and the credential socket. Without
the assets, the route displays an unavailable page and registers no
permission actions.

The list uses status-only reads. Browser Accessibility, Screen Recording
and Full Disk Access come from band 3, and Input Monitoring uses the
nonprompting preflight. The explicit Messages action checks authorization
against the running Messages app. The explicit Input Monitoring action
creates and immediately invalidates a listen-only tap. Both require
activation on the dedicated setup document. System Settings opens one of
the fixed privacy panes. A helper or backend row displays Not verified
until a status read is available from that identity. A connected helper
reports its own status through the signed helper connection. Backend and
CuaDriver retain their own grants and show Not verified.

For the signed checkpoint, verify startup and Refresh cause zero prompts,
each explicit probe targets the browser identity, a skipped checklist
closes, and Relaunch & Verify resumes the selected row. Verify a separate
helper or backend grant never renders as Allowed from the browser's grant.

## Linux

In a Linux desktop package, set `magican_setup_assets_dir` to the
`build-desktop-setup/` output from the unified-ui source that includes the
Linux checklist rows and the relocated `PermissionRow`. The Linux rows
consume the native `notes` field so the session-wide Accessibility disclosure
is visible before the action, and expose the start-at-login toggle.

The checklist also runs on Linux (P7-linux L14), at the same
`magican://settings/setup`. Run and Connect stay macOS flows. Linux has no
per-app grants, so the rows (`setup_linux_rules.h`) are a session switch, a
service that is there or not, or a plain reading: Accessibility, Screen
Recording, Input Monitoring, Microphone, the credential store (the Secret
Service on the session bus), CuaDriver (installed or not) and start at login
(an XDG autostart entry, toggled by its button through `login_item_mutation`).

Only Accessibility and Screen Recording have an action that asks the OS, and
only on an explicit click of the checklist document, as on macOS. The
Accessibility action flips the desktop session's `org.a11y.Status.IsEnabled`,
which affects every app, not only Magican, so the row's text and the reply to
the click say so. The status reply carries each row's text in a `notes`
dictionary for the page to show. The OS adapters (PermissionStatus,
PermissionRequest) are registered with `SetLinuxSetupOs()`; without them every
permission row reads "unknown".
