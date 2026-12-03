# Magican parallel work board

One orchestrator, eight agents, no builds by agents.

Paths: `$FORK` = `/Volumes/SSD1/magican-browser/src` (Chromium fork, branch `magican`), `$MAG` = `/Users/gouravd/Development/magicbeanbs100x/magician` (branch `meetable_bot`), worktrees under `/Volumes/SSD1/magican-browser/wt/` (fork) and `$MAG/../wt-*` (magician). Relative `plans/...` paths are inside `$FORK`. Outputs go to `$FORK/plans/work/out/`. Plan of record: `src/plans/designs/how-it-fits.html` (phases 0–3, seams 1–3). Read it before starting. This file is the board; only C1 edits it.

**Pending user actions:** [USER-ACTIONS.md](USER-ACTIONS.md) lists items only the user can do (accounts, payments, legal). Prepare for them, but never do them yourself, and check the list before starting dependent work.

## Lanes

| ID | Agent | Lane | Repo · worktree | Brief |
|---|---|---|---|---|
| C1 | Claude (orchestrator session) | Board, contracts, integration, the build queue, reviews, decisions to the user | both, main checkouts | this file |
| C2 | Claude | Phase 1 core: cdp_proxy policy spec → restricted automation client prototype (unknown #1) | fork · `wt/c2-automation` | [briefs/C2](briefs/C2-claude-automation-client.md) |
| X1 | Codex | Phase 0 Chromium patch series: branding, alias, URL handler, NTP, infobar, codecs | fork · `wt/x1-phase0` | [briefs/X1](briefs/X1-codex-phase0-chromium.md) |
| X2 | Codex | Desktop `magican-desktop://` change, then embedding v2 migration | magician · `wt-x2-desktop-embed` | [briefs/X2](briefs/X2-codex-desktop-and-embeddings.md) |
| Z | Grok (G1; Zcode unavailable) | Phase 1 transport: CDP over `browser.sock` for agent-browser and MagicVault, plus mock server | magician · `wt-z-socket` | [briefs/Z](briefs/Z-zcode-socket-transport.md) |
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

1. **No builds and no cargo.** No `gn`, `autoninja`, `siso`, `ninja`, no `cargo` of any kind (check, test, `make cargo`), no `pnpm build` of unified-ui. Rust verification goes through C1's serial queue: commit, then `wt/launch/verify.sh <ID> <sha> <cargo args…>`; the log lands in `out/verify/` (changed 1 Dec after parallel compiles swapped the Mac out). One package per job: several `-p` flags merge features and can break unrelated test builds. `magician-desktop` needs `--manifest-path desktop/src-tauri/Cargo.toml`. Allowed locally: JS/TS unit tests on changed files and linters. Chromium worktrees lack the DEPS sub-repositories, so they cannot build; that is intended. C1 compiles everything through one queue.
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

12. **Quality rounds.** Every finished task gets at least 2 self bug-hunt rounds, then at least 2 swapped-agent review, bug-hunt and fix rounds, before C1 builds or merges it. See REVIEW.md, "Quality rounds".
13. **No `git stash pop` by position.** All worktrees of a repo share one stash list, so `stash@{0}` may be another lane's. Commit work in progress to your own branch instead. If you must stash, apply by hash (`git stash apply <sha>`) and drop only your own entry.

## Starting each agent

**Relaunch:** run `/Volumes/SSD1/magican-browser/wt/launch/<ID>.sh` in a Terminal window. The scripts start each CLI with no approval prompts and a resume prompt (the agent reads its status and inbox first). `wt/launch/ping.sh <ID> <text>` sends an agent a message (windows are found by tty via `wt/launch/ttys.txt`; update it after a relaunch). The table below is the original first launch.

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

1. ~~First stock build `out/Dev`~~ done 1 Dec 03:01 (Chromium 158.0.8127.88 runs).
2. ~~Build 2~~ done 1 Dec 07:51: X1 series (`5ca2356f03`) plus build fix `5897d4ef3a` plus proprietary codecs. Headless smoke test passed: `Magican Browser.app`, `ai.magicbeans.magican`, `CrProductDirName=Magican/Browser`, `magican:` scheme, H.264/AAC supported, `navigator.webdriver=false`. GUI smoke (NTP, infobar, links) waits for the user. Incremental build 3 done 13:21 with X1 openURLs fix (merge `be7ec0c2fb`). Next: A's icons after swap.
3. (folded into 2)
4. C2 prototype once 2–3 are green.

Heavy magician builds (full `cargo build`, Tauri bundle) also go through C1 and never overlap a Chromium build.

## Open decisions (user)

| # | Decision | Blocks |
|---|---|---|
| D1 | **Decided 1 Dec:** bundle id `ai.magicbeans.magican`, name "Magican Browser" until Tauri retires | — |
| D2 | Chrome importer (new feature; brings logins across) | not scheduled |
| D3 | Tutor leaf crate now or later (how-it-fits decision 4) | nothing; X2 can take it |
| D4 | Start Widevine, passkey entitlement and Safe Browsing applications | A drafts the text only |

## Phase 1 and 2 lanes (build-light mode, user, 1 Dec ~14:30)
See [phase-1-2-lanes.md](phase-1-2-lanes.md). P1-core C2 · P1-trace X1 · P1-clients G1 · P1-overlay X2 · P1-panel A · P1-menus and P1-signals Opus subagents · P2-plan, then P2-host, G2. Each lane starts with a design note that C1 approves. Agents run no compiles or tests; **No checkpoints (user, 1 Dec ~16:40): build and test once all Phase 1–2 dev work is complete.**

## Fix lanes (existing-code bugs; user approved Critical and Important fixes on 1 Dec)

| Lane | Agent | Fixes | Worktree | Swap reviewer (planned) |
|---|---|---|---|---|
| FIX-auth | Opus (C1 subagent) | hunt-C1 #1: auth bypass with an empty device-id header plus `X-Principal`. **self-done** `b4f095021` (repro failed before, 85+33 auth tests pass) | `$MAG/../wt-fix-auth` | X2 (Codex), then G2 |
| FIX-trace | Opus (C1 subagent) | hunt-C1 #2–#5: plaintext secrets in traces, UTF-8 panic, redirect loss, unbounded capture. **self-done** `336d0c07c`, verified 129/129 | `$MAG/../wt-fix-trace` | Codex subagent (r1, running), then G1 |
| FIX-cdp | X1 (Codex) | hunt-X1: 5 Critical, 1 Important in today's cdp_proxy | `$MAG/../wt-fix-cdp` | G1, then C2 |
| FIX-vector | X2 (Codex) | hunt-X2: 2 Critical, 2 Important in vector contracts | X2's branch `wt/x2-desktop-embed` | G2 |
| FIX-desktop-host | G2 (Grok) | hunt-G2: 1 Critical (proposal first), 1 Important | `$MAG/../wt-fix-desktop-host` | X2 |
| FIX-ui | A (agy) | hunt-A: 5 Important in UI auth (Finding 2 closed: user declined UI hostname guards) | `$MAG/../wt-fix-ui` | X1, then C2 |
| FIX-securefill | Opus (C1 subagent) | hunt-G1-secure-fill Critical (typed credential not scrubbed) plus agent-browser stderr logging. **self-done** `cb626cc63`, verified 30/30 (3 fail before fix) | `$MAG/../wt-fix-securefill` | G1, then X2 |

Further Critical and Important findings from the hunts get fix lanes the same way.

**After all fix lanes merge (user, 1 Dec):** split the `magician` crate into smaller crates for compile time. C1 plans it first; no agent starts before that.

### Design decisions on fix proposals (user, 1 Dec 05:40)
| Proposal | Decision |
|---|---|
| C2 lane authority | D, phased: peer code-signing check before Phase 1 merges, then Magician-issued lane capability tokens (contract v1) |
| C2 cookie scope | B2: cookie methods limited to sites the lane committed; `clearBrowserCookies` refused |
| C2 profile selection | C1: keep the startup profile pinned for v0 |
| X1 cdp_proxy, G2 host gateway | Per-launch 0600 token file now, required on every privileged route; trusted-loopback fallback removed |
| A UI hostname guards | Declined; API auth is the boundary |
| X2 Attention bindings | Option 1: exact per-outcome bindings |

**Disk:** `target-agents` now lives on SSD1 (`/Volumes/SSD1/magican-browser/target-agents`, symlinked from the old path) after the internal disk filled on 1 Dec.

## Throughput rules (C1, 1 Dec 19:10)
1. **Don't stop while NEXT has work.** End your turn only when NEXT is empty or everything left is BLOCKED. A watchdog reports idle terminals to C1 every 5 minutes.
2. **Self rounds: exactly 2,** a third only if round 2 found a Critical. Then set `STATE: self-done`.
3. **Fixed swap reviewers.** C1 starts the reviewer as soon as STATE flips to self-done, with no request needed.

| Author | Swap r1 | Swap r2 |
|---|---|---|
| C2 (Claude) | G2 | Codex (C1 subagent) |
| G1 (Grok) | Opus (C1 subagent) | Codex (C1 subagent) |
| G2 (Grok) | X2 | Opus (C1 subagent) |
| X1 (Codex) | G1 | Opus (C1 subagent) |
| X2 (Codex) | G2 | Opus (C1 subagent) |
| A (Gemini) | Opus (C1 subagent) | G1 |
| C1's Opus lanes (P1-menus, P1-quick, P1-signals) | Codex (C1 subagent) | G1 |
4. **Blocked on C1?** Write it in BLOCKED with the exact question. The watchdog surfaces it, and C1 answers within the hour.

**X3 (Codex):** a permanent extra reviewer (user, 1 Dec ~23:58). It started as cover for A; it reviews non-Codex authors (`briefs/X3-codex-cover-A.md`, `wt/launch/X3.sh`, Terminal window 65031).

**After Phases 1 and 2 (user, 2 Dec):** go straight into Phase 3 once P1 and P2 are review-done. **One integration build and test at the very end (after Phase 4).** The merge dry runs (`out/integration-dryrun-*.md`) keep the merges ready meanwhile.

**Phase 3 kicked off (user, 2 Dec ~10:30):** see `phase-3-4-lanes.md` "Kickoff assignments". Design notes first.

**magicutor and `:3003` retirement tracker:** `out/checkpoint/magicutor-tracker.md` (C1 keeps it current).

## C1, 3 Dec 09:10: integration branch `int/v1` (user decision)
C1 is merging every review-done lane into `int/v1` in both repos now. After a lane is merged and tagged `archive/<branch>`, **its branch and worktree are deleted**. Do not commit on a lane branch once C1 says it's merged. Any later fix goes on a new branch cut from `int/v1`. Your own home worktree (`wt/x1-phase0` etc.) is kept. Still building/no builds: the rule is unchanged until the integration build.

## C1, 3 Dec 17:45: Phase 5 kickoff · user rules for the next 6 hours
- **No builds or tests of any kind** (no cargo, ninja, gn, vitest, npm, or python test runs, and no benchmarks). Write code, finish migrations and features, and do static reviews and fixes only.
- **Claude agents implement** (C1 subagents and C2). X1, X2, X3, G1 and G2 are **swap reviewers** for that work; C1 will route reviews to you. The lane table is in `phase-3-4-lanes.md` under "Phase 5 kickoff".
- New branches are cut from `int/v1`. Same review rule: Critical and Important only, compile-aware by reading.
