# Z · Zcode (GLM) · Phase 1 transport: CDP over `browser.sock`

Read first: `$FORK/plans/work/README.md` (rules) and `$FORK/plans/work/contract-browser-sock.md` (your spec). Repo: `$MAG`. Follow `$MAG/AGENTS.md`.

## Goal
The Rust side can talk CDP to the Magican browser over the unix socket, with no extension and no :3003. Decision 2 in how-it-fits: **keep the agent-browser CLI, add a transport**; do not import it as a library.

## Worktree
`git -C $MAG worktree add $MAG/../wt-z-socket -b wt/z-socket meetable_bot`.

## Tasks, in order
1. **Mock browser** (do this first; everything else tests against it). A small Rust test-support crate or module that binds a temp unix socket with mode 0600, speaks the contract's NUL framing, enforces the hello, replays fixtures from `fixtures/` and refuses a configurable method list with `-32601`. Write the fixtures listed in the contract §Test fixtures.
2. **agent-browser transport.** The fork is `$MAG/.cache/agent-browser-src-v0.41.0-magician` (Rust, Apache-2.0; CDP client under `cli/src/native/cdp/`, WebSocket-only today). Add a transport selected by a `unix:` endpoint (for example `--cdp unix:/path/browser.sock`) that sends hello, then reuses every existing CDP code path. Keep the diff small and isolated (one new module plus the selection point), since it is a fork we must keep rebasing. Find out how magician builds and vendors this fork, and record it in your status.
3. **MagicVault transport.** `magicvault_effect::cdp::CdpBrowser` (used at `$MAG/magician/src/magician_v2/execution/primitive_dispatch/browser/secure_prompt_fill.rs:573`, `CdpBrowser::connect(&endpoint)`). Locate the crate through `Cargo.lock`/`Cargo.toml`, and add the same `unix:` endpoint support. If the crate is vendored or external, write in your status where the change must land before editing.
4. **Tests.** For both clients: hello, a normal request and response, an event, a denied method surfaced as an error (never retried), oversize message, socket missing, peer closes mid-request.

## Constraints
- `nice -n 19 cargo test -p <crate>` for the crates you touch only. No full workspace build.
- No behaviour change for existing WebSocket endpoints.
- Do not change the contract. Questions or gaps go under `BLOCKED ON` in `$FORK/plans/work/status/Z.md`; C1 decides.
- Zcode runs as a desktop app, so keep your status file current; it is how C1 sees your progress.

## Done when
Mock, both transports and their tests pass, committed on `wt/z-socket`, status `review`. X2 reviews, then C2 checks the fit against the browser prototype.
