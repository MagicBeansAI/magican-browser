# X1 · Codex · Phase 0 Chromium patch series

Read first: `plans/work/README.md` (rules), `plans/designs/how-it-fits.html` Seam 1 and "Order of work · Phase 0".

## Goal
A Chromium that opens Magican: our name and bundle id, Home on new tab and startup, `magican://` as both display alias and macOS URL handler. UI and server unchanged. Outcome per how-it-fits: exactly what Magican in Chrome does today, inside our build.

## Worktree
`git -C $FORK worktree add /Volumes/SSD1/magican-browser/wt/x1-phase0 -b wt/x1-phase0 magican`. Cannot build. **One commit per item below**, in this order, each compilable on its own, so C1 can bisect.

## Items
1. **Branding.** `chrome/app/theme/chromium/BRANDING` (today: `PRODUCT_FULLNAME=Chromium`, `MAC_BUNDLE_ID=org.chromium.Chromium`). Set the product name to "Magican" and the bundle id to the placeholder `ai.magicbeans.magican` (decision D1 pending; keep it in this one file so it is a one-line change). Do not call the app bundle "Magican.app" while Tauri's Magican.app is installed: confirm how the output bundle name is derived and propose a distinct name in your status. Icons: wire the paths only; agent A delivers the image files into `wt/a-design`, and C1 copies them over.
2. **API keys infobar off.** `chrome/browser/ui/startup/google_api_keys_infobar_delegate.cc` and its caller: suppress it for our build without a command-line flag.
3. **Display alias.** A `BrowserURLHandler` rewrite pair added in `ChromeContentBrowserClient::BrowserURLHandlerCreated` (`chrome/browser/chrome_content_browser_client.cc:5228`), modelled on `chrome/browser/search/search.cc:409-450`: `magican://x` → `http://127.0.0.1:3002/x` for top-level loads, reverse rewrite so the omnibox shows `magican://x`. A switch `--magican-ui-origin=<origin>` swaps the origin (dev uses `http://127.0.0.1:5173`). Mapping per Tauri's `deep_link_path` (`$MAG/desktop/src-tauri/src/main.rs:169`): `magican://task/x` → `/task/x`, empty → `/home`, query and fragment kept. Read that function; match it exactly; cite it.
4. **New tab and startup open Home.** Through the same alias (`magican://home`), not a hard-coded loopback URL.
5. **`magican://` URL handler.** Add the scheme to `CFBundleURLSchemes` in `chrome/app/app-Info.plist`. URLs arrive at `application:openURLs:` (`chrome/browser/app_controller_mac.mm:2060`) and go through item 3. Two routes are not pages: `magican://connect?kind=desktop` and `magican://android-observation[/play-integrity]`. Re-send those as `magican-desktop://…` (same path and query) via `NSWorkspace openURL:`, and do not open a tab for them.
6. **Codecs (no code).** Write in your status the exact `args.gn` lines C1 should add (`proprietary_codecs`, `ffmpeg_branding`) and any gotchas you find in `media/media_options.gni`. C1 applies them after the first build.

## Rules specific to this lane
- Keep every change in `chrome/` under a clear `// Magican:` comment, so rebasing on new Chromium releases (every two weeks) stays easy.
- Never touch `chrome/browser/magican/automation/` (C2).
- The page's real origin stays `http://127.0.0.1:3002`. Do not grant it anything because it is ours.

## Done when
Six commits on `wt/x1-phase0`, each with a test or a manual check written in the commit body, and status set to `review`. C1 builds and smoke-tests them one at a time.
