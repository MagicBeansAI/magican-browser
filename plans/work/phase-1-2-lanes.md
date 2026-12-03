# Phase 1 and Phase 2 lanes (build-light mode)

The user decided this on 1 Dec. Agents write features and review them statically. Nobody compiles or tests between checkpoints. C1 runs an integration type-check, plus a Chromium incremental build, every 6–8 hours, and sends compile errors back to their authors as Critical findings. Full tests run at phase boundaries. Phase 3 (remote backend) stays parked.

Sources: `plans/designs/how-it-fits.html` ("Four phases"), `out/G1-extension-duties.md` (duty table, §2), `out/G2-tauri-inventory.md`, `out/C2-cdp-policy-spec.md`, `contract-browser-sock.md` plus `out/contract-browser-sock-v1-draft.md`.

## How every lane starts
1. **Design note first:** `out/design-<ID>-<lane>.md`, 1–2 pages. It covers the seam (who calls whom, the message or Mojo or HTTP shape), the files you will touch with `path:line`, how the extension path keeps working until cutover, and what you will not do. C1 approves or adjusts within the hour. No code before approval.
2. **Then code, in small commits:** compile-aware self rounds (REVIEW.md, "Compile-aware review"), then swap rounds.
3. **Coexistence:** until Phase 1 cutover, the extension and `:3003` keep working. New in-browser behaviour sits behind one switch, `--magican-native-automation`, off by default, and Magician picks the path at run start. Nothing removes extension code in Phase 1 until C1 calls cutover.
4. **No new features.** Port behaviour as it is (G1 §2 "size" and "native home"). Rows G1 marks dead or "do not port" stay unported: `DEEP_QS`, the overlay files, the Gmail latency hook, debug-page registration, endpoint discovery, and the borrowed bearer.

## Phase 1: replace the extension

| Lane | Agent | Scope (G1 §2 rows) | Repo |
|---|---|---|---|
| **P1-core** | C2 | The restricted in-process client, already in progress: code-signing gate, lane tokens (browser side), cookie scope B2. Then window and tab lifecycle for a thread; task tab groups and the background-tab surface; the CDP setup store; the `Runtime.evaluate` rewrite; the `api_replay` decision; and the in-process execution-status observer that replaces the poll and stale-run cleanup. | fork `wt/c2-automation` |
| **P1-trace** | X1 | Finish FIX-cdp first. Then the trace and drain sources in the browser: response-body capture for API mining and the auth-header drain, feeding Magician's `trace_storage` so redaction stays in one place (the `trace_redact` module from FIX-trace). Then the V8 inspector patch (C2 extension-worlds proposal, option A). | fork, a new branch `wt/x1-phase1` |
| **P1-clients** | G1 | The Magician side of `browser.sock`. Move the five CDP sockets (G1-callers: agent-browser sessions, Live Stage, browser sign-in, Edge dispatch, secure fill) onto the socket. Magician mints and passes lane tokens (contract v1 `grantLane`/`revokeLane`/`grantUnscoped`). Run-start path selection by the switch. Builds on lane Z. | magician `wt-p1-clients` (C1 creates it) |
| **P1-overlay** | X2, after the Desktop Important fix and the Attention bindings | Visual overlay (cursor, spotlight, status text), plus the Stop, pause and escalation controls (Resume, Done, Keep trying, Cancel). Browser-injected isolated-world UI driven by the automation client's input events. Not the PiP overlay. | fork, a new branch `wt/x2-overlay` |
| **P1-panel** | A, with design support from C1 | The side panel entry hosting a Magician web page: start a run, connection status, activity feed, HITL bridge pairing and per-run browser choice, ambient pairing. The web page lives in `ui/unified-ui`; a thin side-panel registration in the fork loads it through the `magican://` alias. Live preview only if C1 confirms it is still mounted (G1 says the ExecutionPanel no longer mounts it). | magician `wt-p1-panel` and fork (small) |
| **P1-menus** | Opus subagent (C1) | Context menus: Ask Magican (selection, editable, page), Save selection to Notes, the contextual-assist DOM probe and visible-tab capture (`CopyFromSurface`, not `captureVisibleTab`). | fork, a new branch `wt/p1-menus` |
| **P1-signals** | Opus subagent (C1), after P1-menus | Ambient browsing signals (a `WebContents` observer plus a small renderer snippet), batch upload and pairing; the WhatsApp ring watch and the cross-tab banner as one infobar. | fork, a new branch `wt/p1-signals` |

Phase 1 is done when, with the switch on, every row above works without the extension and the extension can be uninstalled. That is the "no extension, no :3003, no debugger banner" outcome in how-it-fits. Then come the full test pass and the reserve-model security review of C2's gate.

## Phase 2: retire Tauri, duty by duty

| Lane | Agent | Scope | Repo |
|---|---|---|---|
| **P2-plan** | G2, after the host-token fix | Turn `G2-tauri-inventory.md` into the Seam 3 table: each of the 188 commands, 11 windows and 31 gateway routes gets its target (browser process, browser-owned helper, Magician server, or drop as dead), a size, and an order. Mark TCC and Keychain dependencies: which grants move to the browser bundle, and what re-prompts the user. Output: `out/P2-seam3-table.md`. This sizes Phase 2. | read-only, then the table |
| **P2-host** | G2, after C1 approves the table | Serve `/host/*` from the browser on the same TCP contract (`:3017`, the host token from FIX-desktop-host), route by route, in the table's order. Tauri keeps serving each route until the browser's version is checked at a checkpoint. | fork, a new branch `wt/g2-host` |
| **P2-edge** | after P2-plan | Move the Edge client into the browser. | to be assigned at the next checkpoint |
| **P2-helpers** | later | Voice, overlay and orb as browser-owned helpers; migrating credentials and TCC grants. Needs P2-plan's TCC section and a user decision on the re-prompt UX. | not yet |

## Checkpoints (C1)
Every 6–8 hours:
- **Rust:** for each branch with new commits, `cargo check` its head at debug level 0 in `wt-verify`, one package per invocation, plus `--manifest-path desktop/src-tauri/Cargo.toml` when Desktop is touched.
- **Chromium:** merge reviewed fork branches into `magican` and run an incremental build. Unreviewed in-progress fork branches build on a throwaway `checkpoint-N` branch that is never merged.

Results go to `out/checkpoint/<N>.md`; errors go to each author's inbox.

**The `magician` crate split** waits for a quiet window after the fix lanes merge (user, 1 Dec).
