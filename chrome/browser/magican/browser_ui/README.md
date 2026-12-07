# Packaged unified-ui

Run `npm run build:browser` in Magician's `ui/unified-ui/` directory. Set the
fork GN argument to its staged output before generating the browser build.

```gn
magican_browser_ui_assets_dir = "/absolute/path/to/ui/unified-ui/build-browser-assets"
```

Chromium includes the two staged files in its resource pack. The browser
serves the assets from `chrome-untrusted://magican-app`. `magican://home` and
the desktop New Tab route resolve to the packaged app. Exact assets are served
with their MIME types. Client routes use the SPA document, while missing
generated assets and API paths fail as missing resources. Only packaged
scripts and the hashes of inline build scripts are admitted by script CSP.
The exact packaged origin can reach the loopback engine and browser host
gateway without a Local Network Access prompt. Other origins retain their
existing policy.

In a non-official build, start Vite and launch the browser with
`--magican-ui-dev-url=http://127.0.0.1:5173`. The value must be an HTTP(S)
loopback origin with no extra path or credentials. The legacy
`--magican-ui-origin` switch is a non-official alias. The stored
`host_gateway.ui_url` setting is no longer a browser launch override. Official
macOS and Linux builds require staged assets and ignore both preview switches.

The packaged page uses the local engine at `http://127.0.0.1:3002` for scoped
HTTP requests, streamed replies and WebSocket sessions. The native browser
bridge still brokers a local password sign-in from the committed login page.
The offline screen still uses the loopback health check and its existing
recovery flow. Loading a packaged document itself requires no engine.

### Launch at login

The macOS Settings socket owner applies an explicit saved
`general.launch_at_login` at startup and when it changes. The browser registers
its main app with Service Management when it needs a new entry. It keeps an
entry already adopted by Desktop retirement and removes both its own modern
and legacy entries when the user turns the preference off. Missing or invalid
preferences leave the login setting alone. Changes apply while the browser is
running.

### Everyday Magic hosts

`--enable-features=MagicanEverydayMagic` enables the Everyday Magic Feed
and Ear mounts on the packaged regular-profile UI. The existing Magican
toolbar entry opens the side panel. Choose Ear in the panel's view switch.
The Ear's path is `/everyday-magic/ear`. That document is outside the
Thread binding path and cannot create child frames in the panel.

`/_magican/everyday-magic.txt` is a presentation marker for the current
document. It returns `feed` for Home or Feed and `panel` or `ear` for
the relevant document in the browser-owned Magican panel. Other documents
get an empty marker. The authenticated Magician session still governs all
offers and owner actions.
