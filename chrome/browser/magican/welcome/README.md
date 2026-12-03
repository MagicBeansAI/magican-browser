# Magican desktop Welcome

The macOS browser embeds the standalone unified-ui bundle from
`ui/unified-ui/build-desktop-welcome/`. Set `magican_welcome_assets_dir` to
the absolute directory containing `index.html`, `welcome.js`, and
`welcome.css`. The regular-profile alias is `magican://welcome`, backed by
`chrome://magican-welcome/`.

Chromium's first-run sentinel schedules Welcome for the initial profile.
That same prepare arms one new tab with `?new-desktop=1` so the Magician
home can store Lite for a workspace that has no display preference yet.
A later new tab, and any profile that was not in first run, does not get
the marker.
The pending display is saved separately, so a background launch can hand
off to the first normal browser window in the same process or after a
restart. Showing the packaged window completes the display state. Setup
progress belongs to the setup engine. Headless, test, app and kiosk paths
skip automatic display. Settings → Appearance → Welcome to Magican can
reopen the frameless window. Browser import opens in a separate tab. When
Safari's direct import relaunches Magican, the restored tab can return to
the initiating profile's Welcome. The return checks setup readiness before
showing Bring your stuff, including if Welcome has already been reopened.

Non-official debug builds can open the Vite preview with
`--magican-onboarding-dev-url=http://127.0.0.1:5173/`. The preview accepts
literal loopback URLs outside the configured live Magician UI origin.
It uses a separate off-the-record context and receives only fixture data
from the bundle. Its WebContents receives no production Magican document
bindings. The navigation throttles keep it on its own origin, and popup
creation is blocked.
Other builds ignore the flag. The packaged host uses bundled assets and system
font fallbacks for remote theme fonts.

The generated page exposes `window.magicanWelcome.setup` with the same
`getSnapshot`, `plan`, `command`, `continueStep`, and `watch` interface as
the unified-ui `SetupClient`. The native boundary admits the active main frame
of the dedicated packaged window and checks the operation and typed payload.
Optional native voice, permission and sign-in operations require a gesture
and return explicit unavailable errors until their services are connected.
The standalone onboarding bundle continues to use its fixtures. No stub
claims installation readiness or saves first-run completion.
