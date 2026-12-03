# Pending user actions

These need the user: accounts, payments, legal, or decisions. Agents can **prepare** each one (drafts, checklists, code behind flags) but must not do the action itself. Before starting dependent work, check this list. When the user completes an item, C1 moves it to "Done" with the date.

| # | Action | Who prepares | Unblocks | Status |
|---|---|---|---|---|
| U1 | **File Apple's default-browser entitlement** `com.apple.developer.web-browser` for `com.magicbeans100x.magican` (Apple Developer account → managed capability request). Lead time is the long pole. | M-ios lane: M0 removes `NSPhotoLibraryUsageDescription`, adds http/https schemes and shows a URL field on launch (see `out/design-M-ios.md`) | M-ios M3: entitlement key in Release, flag default on | pending |
| U2 | **App Store submission settings for iOS:** answer "Unrestricted Web Access" in the age rating (likely 18+); update the privacy label (browsing history, other user content). | M-ios lane: the privacy manifest entries | iOS public release | pending, at submission |
| U3 | **Legal check:** DuckDuckGo Tracker Radar is CC BY-NC-SA (non-commercial) and EasyList/EasyPrivacy are GPL / CC-BY-SA. Lists are downloaded on user opt-in, never bundled, and the app is free. Confirm that's acceptable before a public launch. | M-ios: shows licences and attribution in the picker | iOS / Android public release | pending |
| U4 | **Order the Android build host:** Hetzner EX63 (first choice), else AX102, else boat.dev xlarge (`out/android-build-host.md`). Install Ubuntu 24.04 LTS and add an SSH key for C1. | C1: setup checklist (depot_tools, `target_os=["android"]`, `out/Android`) | Android Chromium lane (any build) | pending |
| U5 | **Cloudflare R2 bucket and keys** for the nightly restic backup (memory: magician-data-backup). Add them yourself to `~/.config/magican-bench/keys.env`; agents never read that file. Then say "go". | Scripts are ready on meetable_bot (`scripts/backup/`) | Backups running, Phase 3 / remote restore | pending |
| U6 | **Licence applications:** Widevine (Google), the passkey/WebAuthn browser entitlement (Apple, macOS), Safe Browsing / Web Risk (Google). | A: drafts in `out/A-applications.md` | Netflix-style DRM, passkeys in Magican Browser, Safe Browsing | pending (open decision D4 on the board) |
| U7 | **Spotlight:** System Settings → Spotlight → Search Privacy → add `/Volumes/SSD1`, so build output isn't indexed. | — | Machine responsiveness during builds | pending |
| U8 | **Open decisions** from the board: D2 Chrome importer (new feature), D3 Tutor leaf crate timing. | C1 | — | pending |
| U9 | **Provision the Cloudflare enrollment ingress proof on the server.** With Zone Read and Zone Transform Rules Write for the selected zone, run `MAGICIAN_CONNECT_ACCESS_ENROLLMENT_PROOF=1 bash scripts/ensure-connect-access.sh` on the server host, then restart Magician and verify a new pairing. | X1 | Verified gateway delivery for public HTTPS enrollment | pending |

## Done
- 1 Dec: D1 bundle id and name; the Phase 0 GUI smoke test (all good except `magican-desktop://`, which waits on X2's Desktop change).
