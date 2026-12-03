# Magican desktop Welcome

The macOS browser embeds the standalone unified-ui bundle from
`ui/unified-ui/build-desktop-welcome/`. Set `magican_welcome_assets_dir` to
the absolute directory containing `index.html`, `welcome.js`, and
`welcome.css`. The regular-profile alias is `magican://welcome`, backed by
`chrome://magican-welcome/`.

On a normal process startup, Chromium's cached first-run sentinel decision
controls automatic display. When eligible, Welcome takes the place of the
stock first-run dialog. The browser opens a centered frameless window for
the regular profile and leaves ordinary browser startup intact. The window
skips headless, testing, app, kiosk and suppressed first-run/startup windows.
Use **Settings → Appearance → Welcome to Magican** to reopen it. Escape and
Browse for now return to the browser. Browser import opens in a normal tab
and leaves the Welcome page alive. An unbundled build skips automatic
display and offers a fallback page when opened explicitly from Settings.

Non-official debug builds can open the Vite preview with
`--magican-onboarding-dev-url=http://127.0.0.1:5173/`. A valid explicit
preview also works for an existing profile. Automatic startup still respects
the skip flags. Only literal loopback hosts are accepted. Both loader and
loaderless navigations are kept on the chosen origin and popups are denied.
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
