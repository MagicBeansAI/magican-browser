# Magican parallel work board

One orchestrator, eight agents, no builds by agents.

Paths: `$FORK` = `/Volumes/SSD1/magican-browser/src` (Chromium fork, branch `magican`), `$MAG` = `/Users/gouravd/Development/magicbeanbs100x/magician` (branch `meetable_bot`), worktrees under `/Volumes/SSD1/magican-browser/wt/` (fork) and `$MAG/../wt-*` (magician). Relative `plans/...` paths are inside `$FORK`. Outputs go to `$FORK/plans/work/out/`. Plan of record: `src/plans/designs/how-it-fits.html` (phases 0–3, seams 1–3). Read it before starting. This file is the board; only C1 edits it.

## Lanes

| ID | Agent | Lane | Repo · worktree | Brief |
|---|---|---|---|---|
| C1 | Claude (orchestrator session) | Board, contracts, integration, the build queue, reviews, decisions to the user | both, main checkouts | this file |
| C2 | Claude | Phase 1 core: cdp_proxy policy spec → restricted automation client prototype (unknown #1) | fork · `wt/c2-automation` | [briefs/C2](briefs/C2-claude-automation-client.md) |
| X1 | Codex | Phase 0 Chromium patch series: branding, alias, URL handler, NTP, infobar, codecs | fork · `wt/x1-phase0` | [briefs/X1](briefs/X1-codex-phase0-chromium.md) |
| X2 | Codex | Desktop `magican-desktop://` change, then embedding v2 migration | magician · `wt-x2-desktop-embed` | [briefs/X2](briefs/X2-codex-desktop-and-embeddings.md) |
| Z | Zcode (GLM) | Phase 1 transport: CDP over `browser.sock` for agent-browser and MagicVault, plus mock server | magician · `wt-z-socket` | [briefs/Z](briefs/Z-zcode-socket-transport.md) |
| G1 | Grok | Inventory of the extension's non-CDP duties → native homes | read-only; writes only its output file | [briefs/G1](briefs/G1-grok-extension-inventory.md) |
| G2 | Grok | Inventory of Tauri's 182 commands and 11 windows (Phase 2 step 1) | read-only; writes only its output file | [briefs/G2](briefs/G2-grok-tauri-inventory.md) |
| A | agy | Branding assets, theme token export, design-doc updates, licence application drafts | fork · `wt/a-design` | [briefs/A](briefs/A-agy-design-and-branding.md) |

Reserve models (GPT Astra 6.2, Fable 5.2): one security review of C2's automation gate before Phase 1 merges. Nothing else.

## Dependencies

```
C1 contract-browser-sock.md ──► Z (transport)  ──► C2 integration test
C2 policy spec ────────────────► C2 prototype ──► reserve-model security review
X1 patch series ───────────────► C1 build queue (after first build completes)
G1 inventory ──► C2 / C1 (Phase 1 non-CDP duties plan)
G2 inventory ──► C1 (Phase 2 sizing)
X2 desktop change ─ ships with X1's URL-handler patch (same release)
A icons ───────► X1 branding patch (X1 wires paths; A supplies files)
```

## Review pairs (reviewer is at least as strong as the author)

| Output | Reviewer |
|---|---|
| X1 patches | C1, before they enter the build queue |
| X2 plan and code | C1 |
| Z transport | X2 (after its own lane), then C2 for the contract fit |
| C2 spec | X1 (cross-model read), then C1 |
| C2 prototype | C1, then a reserve model for security |
| G1, G2 inventories | C2 spot-checks G1; C1 spot-checks G2 (sample 15 rows each against the code) |
| A docs and assets | C1 |

## Rules for every agent

1. **No builds.** No `gn`, `autoninja`, `siso`, `ninja`, no full `cargo build`/`cargo test` of the workspace, no `pnpm build` of unified-ui. Allowed: `nice -n 19 cargo check -p <one crate>` and `nice -n 19 cargo test -p <one crate>`, unit tests for one package, linters on changed files. Chromium worktrees lack the DEPS sub-repositories, so they cannot build; that is intended. C1 compiles everything through one queue.
2. **Own worktree, own branch.** Never edit the main checkouts (`/Volumes/SSD1/magican-browser/src` on `magican`, the magician repo on `meetable_bot`). Other people commit to `meetable_bot`; rebase on it, never push.
3. **Read freely, write narrowly.** You may read and grep the main Chromium tree (`/Volumes/SSD1/magican-browser/src`) and the magician repo. Write only inside your worktree and your status file.
4. **Status file.** Keep `plans/work/status/<ID>.md` (in the main fork checkout, untracked) current: `STATE: working|blocked|review|done`, then `DONE`, `NEXT`, `BLOCKED ON`, `COMMITS` (branch + hashes), `FILES TOUCHED`. Update it at every milestone. C1 reads these; it is the only channel other than the user.
5. **Commits.** Small, one concern each, message says what and why. End with your model's attribution line. No pushes, no merges into shared branches; C1 merges.
6. **No new features.** Integration only, per how-it-fits. If the brief seems to need something new, stop and write it under `BLOCKED ON`.
7. **Secrets.** Never read `.env` files, Keychain items, `~/.config/magican-*` or `keys.env`. Never print tokens. Nothing goes to external services except normal package registries.
8. **Cite code.** Every claim about existing code carries `path:line`. Say "unverified" when you have not opened the file.
9. **Stuck for 30 minutes on the same thing:** write it in your status file and move to the next item.

10. **Sparse worktrees.** Fork worktrees only check out the directories their lane needs (X1: `chrome plans`; A: `chrome/app/theme plans`; C2: `chrome/browser content plans`). Read anything else from `$FORK`. If you must edit outside your cone, run `git sparse-checkout add <dir>` and say so in your status.
11. **Cargo.** In magician worktrees, set `CARGO_TARGET_DIR=/Users/gouravd/Development/magicbeanbs100x/target-agents` (shared by X2 and Z; cargo's lock serialises them, which is intended) and prefix with `nice -n 19`.

## Starting each agent

Start prompt (replace ID and brief):
> You are **ID** in the Magican parallel plan. Read `/Volumes/SSD1/magican-browser/src/plans/work/README.md`, then `/Volumes/SSD1/magican-browser/src/plans/work/briefs/<brief>.md`. Work only in your worktree, follow the rules, keep `plans/work/status/ID.md` current, and begin with task 1.

| ID | Command (one terminal each) |
|---|---|
| C2 | `cd /Volumes/SSD1/magican-browser/wt/c2-automation && claude --add-dir /Volumes/SSD1/magican-browser/src --add-dir /Users/gouravd/Development/magicbeanbs100x/magician` |
| X1 | `codex -C /Volumes/SSD1/magican-browser/wt/x1-phase0 --add-dir /Volumes/SSD1/magican-browser/src --add-dir /Users/gouravd/Development/magicbeanbs100x/magician` |
| X2 | `codex -C /Users/gouravd/Development/magicbeanbs100x/wt-x2-desktop-embed --add-dir /Volumes/SSD1/magican-browser/src` |
| Z | Zcode app: open folder `/Users/gouravd/Development/magicbeanbs100x/wt-z-socket`, give it read access to `/Volumes/SSD1/magican-browser/src/plans/work`, paste the start prompt |
| G1 | `grok --cwd /Users/gouravd/Development/magicbeanbs100x/magician --add-dir /Volumes/SSD1/magican-browser/src` |
| G2 | `grok --cwd /Users/gouravd/Development/magicbeanbs100x/magician --add-dir /Volumes/SSD1/magican-browser/src` |
| A | `cd /Volumes/SSD1/magican-browser/wt/a-design && agy --add-dir /Volumes/SSD1/magican-browser/src --add-dir /Users/gouravd/Development/magicbeanbs100x/magician` |

G1 and G2 run in the main magician checkout because they only read; their one output file lives in `$FORK/plans/work/out/`.

## Build queue (C1 only)

1. First stock build `out/Dev` (running since 30 Nov 18:46; ~04:00 1 Dec expected).
2. X1 series, one patch at a time, incremental builds, smoke-test each.
3. `args.gn`: `proprietary_codecs=true`, `ffmpeg_branding="Chrome"` (larger rebuild; batch with 2).
4. C2 prototype once 2–3 are green.

Heavy magician builds (full `cargo build`, Tauri bundle) also go through C1 and never overlap a Chromium build.

## Open decisions (user)

| # | Decision | Blocks |
|---|---|---|
| D1 | Bundle id and display name for the browser (placeholder `ai.magicbeans.magican`, "Magican") | X1 branding commit |
| D2 | Chrome importer (new feature; brings logins across) | not scheduled |
| D3 | Tutor leaf crate now or later (how-it-fits decision 4) | nothing; X2 can take it |
| D4 | Start Widevine, passkey entitlement and Safe Browsing applications | A drafts the text only |
