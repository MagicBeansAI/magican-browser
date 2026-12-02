# C2 · Claude · Phase 1 core: restricted automation client

Read first: `plans/work/README.md` (rules), `plans/designs/how-it-fits.html` Seam 2 and Chromium unknown #1, `plans/work/contract-browser-sock.md`.

## Goal
Replace the extension's CDP path with an in-process restricted DevTools client in the browser, behaving like magicutor's `cdp_proxy` does today. Phase 1 is estimated at 3–4 engineer-months; this lane does the spec and the riskiest prototype first.

## Worktree
`git -C /Volumes/SSD1/magican-browser/src worktree add /Volumes/SSD1/magican-browser/wt/c2-automation -b wt/c2-automation magican` (C1 may have created it already). Cannot build; C1 compiles your commits.

## Tasks, in order
1. **Policy spec** → `plans/work/out/C2-cdp-policy-spec.md`. Read `$MAG/magicutor/src/server/cdp_proxy.rs` (~2.9k production lines) and its tests. Write down, with `path:line` for each rule:
   - target filtering (what an agent may see and attach to)
   - the `Target.*` emulation agent-browser expects (every method and event it relies on; check the agent-browser fork at `$MAG/.cache/agent-browser-src-v0.41.0-magician`, `cli/src/native/cdp/`)
   - ownership tiers and how they key on extension tab ids today, and what they key on in the browser (targetId)
   - denied methods (`Browser.close` and others), input gating, the `Runtime.evaluate` / `DOM.*` / `Page.navigate` refusal cases
   - trace capture hooks (`trace_capture.rs`, including the auth drain at `:521`) and what browser-side source replaces the extension shortcut
   - a table: rule → current code → browser-side home → test case.
   Set your status to `review` when done; X1 and C1 review it.
2. **Settle the contract opens** in `contract-browser-sock.md` §Open by writing proposals into your spec (don't edit the contract; C1 does).
3. **Prototype** in your worktree under `chrome/browser/magican/automation/`:
   - a `content::DevToolsAgentHostClient` with `IsTrusted() == false`, `MayAttachToURL`, file-access overrides and a method filter, modelled on `S/chrome/browser/extensions/api/debugger/debugger_api.cc`
   - the socket listener and NUL-framed reader/writer, reusing the JSON mode of `S/content/browser/devtools/devtools_pipe_handler.cc`
   - the `Magican.hello` handshake and the denied-method error
   - user-input gating at `S/content/app_shim_remote_cocoa/render_widget_host_view_cocoa.mm` (note: `WebContents::IgnoreInputEvents` also blocks CDP input, so it is the wrong hook)
   - GN targets and a unit test file. Keep it behind a `--magican-automation-socket` switch.
   Commit in small steps; write in your status which commit C1 should try to compile first.
4. **Fixture parity**: once Z's fixtures exist, list which of them your prototype should pass and how C1 should run them.

## Do not
- Mark tabs as automated the way test tools do (no `navigator.webdriver`, no infobar). Google sign-in rejects browsers that look automated.
- Gate anything privileged on the page origin `http://127.0.0.1:3002`; any local process can take that port.
- Touch Phase 0 files (X1's lane): `chrome/app/theme/`, `chrome/app/app-Info.plist`, `BRANDING`, URL handler code.

## Done when
The spec is reviewed, and the prototype compiles in C1's queue with its unit tests passing, accepting a hello and refusing a denied method over the socket.
