# A · agy · Branding assets, theme tokens, design-doc updates, application drafts

Read first: `$FORK/plans/work/README.md` (rules), `$FORK/plans/designs/design-language.html`, `$FORK/plans/designs/index.html` (the design index is the single source of truth: every design page is registered in its `PAGES` list; retired work goes to `discarded/`).

## Worktree
`git -C $FORK worktree add /Volumes/SSD1/magican-browser/wt/a-design -b wt/a-design magican`. Brand rule: the consumer product is **Magican**; the runtime and repo are **Magician**. Do not invent a new logo; use the existing one.

## Tasks, in order
1. **Browser icon set.** Source art: `$MAG/desktop/src-tauri/icons/` (`magican-desktop-icon.svg`, `icon.icns`, PNGs). Produce replacements for every file Chromium's Mac build uses, at the same names, sizes and formats, under `chrome/app/theme/chromium/` in your worktree:
   - `product_logo_{16,24,48,64,128,256}.png`, `product_logo_22_mono.png`, `product_logo.svg`
   - `mac/app.icns`, `mac/AppIcon.icon`, and the `mac/Assets.xcassets` contents (inspect the originals for every size and slot; match them exactly; `Assets.car` is compiled, so note in your status how it is produced instead of hand-making it)
   List every file you replaced and every one you could not, in your status. X1 wires paths; C1 copies the files into X1's branch.
2. **Theme tokens to JSON.** Read `$MAG/ui/unified-ui/src/app.css` (12 theme families × light and dark) and `$MAG/ui/unified-ui/src/lib/shared/stores/themeStore.ts`. Write a small Node script (no dependencies) in your worktree at `plans/work/tools/export-theme-tokens.mjs` that emits `plans/work/out/theme-tokens.json`: per theme and mode, every CSS custom property and its resolved value. This feeds the future Chromium ColorProvider mixer; it changes no product code.
3. **how-it-fits additions** (`plans/designs/how-it-fits.html`, keep its existing style and structure):
   - A "Browser features" section: what Chromium gives as-is (extensions with Web Store installs, history, bookmarks, passwords, profiles, Safari and Firefox import), what needs a licence, server or Apple approval (sign-in and sync, H.264/AAC codecs, Widevine DRM, iCloud passkeys, Safe Browsing, web push, auto-update, CRLSet and component feeds), and what Magician replaces (Translate, Lens, history search, on-device AI APIs). Label each "works", "needs licence/server", or "replaced by Magician". Note that login and uploads work; DRM only blocks protected playback.
   - In Seam 2, a note that automation must never mark tabs as automated (`navigator.webdriver`, infobars), because Google sign-in rejects browsers that look automated.
   - Update the index entry's sub-line if the page's summary changes.
4. **Application drafts** → `plans/work/out/A-applications.md`: plain-text drafts the user can send for (a) a Widevine licence for a Chromium-based desktop browser, including VMP signing for macOS, (b) Apple's `com.apple.developer.web-browser.public-key-credential` entitlement, (c) a commercial Safe Browsing route (Google Web Risk API). Leave the company, legal names, contact and figures as `[fill in]`. Do not contact anyone.

## Do not
- Change any C++, Rust or Svelte code.
- Restyle existing design pages beyond the sections above.

## Done when
All four outputs committed on `wt/a-design` (except the out/ files, which stay in `$FORK/plans/work/out/`), status `review`. C1 reviews.
