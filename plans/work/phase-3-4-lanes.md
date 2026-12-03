# Phase 3 and Phase 4 lanes (draft for C1 review)

**Status: APPROVED (user, 1 Dec). KICKED OFF 2 Dec ~10:30 (user: "6 agents are free, start the next phases"), while C2 finishes P2-02 slice 6. Design notes first; C1 approves each before code.**

Source: `plans/designs/roadmap.html`, agreed with the user on 1 Dec. Phase 3 is "Fused and branded"; Phase 4 is the "Wheel". v1 is the end of Phase 4. Style and rules follow `phase-1-2-lanes.md`.

## Ground rules (from the roadmap, restated as lane rules)
1. **Reuse first.** Every Phase 3 surface is an existing `ui/unified-ui` screen hosted by the browser (approach C: web now, native later only where feel needs it). A lane that wants new native code must show, in its design note, why reuse cannot work.
2. **Native only where nothing else can work.** That is three Phase 3 pieces (Go · Do · Teach verbs, the Thread binding bridge, tab purposes) plus the Phase 4 Wheel. Everything else is hosting, wiring and theming.
3. **Teach is the existing Tutor** (`@tutor`, Personal Tutor, App Copilot). It is not the Tape.
4. **Deferred, each with its own later design:** Tape; lanes as storage partitions; apps as top-level tabs; browser-side egress enforcement; Circle in the browser; native polish of the Loom and Thread.
5. **No new server concepts.** Magician keeps its APIs. The browser sends the payloads Magician already accepts from the extension, and emits HITL and escalation events Magician already understands.
6. **Same process as Phases 1 and 2:** a design note first (`out/design-<ID>-<lane>.md`, C1 approves), small commits, 2 compile-aware self rounds, fixed swap reviewers, build-light checkpoints, and full tests at the phase boundary.

## What is reused, and from where
| Reused piece | Where it lives today | Phase 3/4 use |
|---|---|---|
| Feed | `ui/unified-ui/src/routes/(app)/feed/+page.svelte`, `lib/home/feed`, `lib/stores/feedStore.ts` | The new tab page (`magican://feed`); Needs you raises its "Waiting on you" card |
| Chat, crew and history | `lib/magician/chat/ChatPanel.svelte`, `lib/shell/FloatingComposer.svelte`, `PlanModePane.svelte`, `ContextPill.svelte`, `ChatHistoryRail.svelte`, `lib/home/HomeCrew.svelte`, `lib/crew/CrewRosterFrame.svelte` | The Thread (right) and the Loom (left) |
| Startup and offline states | `lib/shell/StartupGate.svelte`, `NetworkStatusBanner.svelte` | The failure behaviour when Magician is down |
| Tutor and App Copilot | `@tutor` flow; prompts `data/magician_v2/prompts/personal_tutor_*`, `app_copilot_policy_*` | Teach |
| API mining and recipes | Magician server (recipe match `data/magician_v2/decision_packs/recipe_match/`, recipe author prompts); trace capture from P1-trace | Unchanged. Do starts the existing chat task, which already runs recipe match and API mining. The browser only supplies the binding and, through P1-trace, the traces |
| Magicutor and extension features | Built in by Phase 1: P1-core (the `:3003` policy), P1-overlay, P1-menus, P1-signals, P1-panel | Phase 3 builds on them; Phase 4's Wheel is P1-overlay plus C2's input gate |
| Side-panel host | P1-panel (`MagicanSidePanelCoordinator`, `wt/a-p1-panel`) | Hosts the Thread, and the Loom as a second, left-aligned entry |
| Contextual-assist probe | P1-menus (`wt/p1-menus`) | The selection read for the binding |
| Task tab groups | P1-core (`browser_automation_host.cc` surfaces) | The base for tab purposes |
| Menu-bar item | P1-quick (done) | Already the menu-bar menu; nothing new in Phase 3 |
| Orb notch | P2-helpers (X2) | Stays as is (user decision); a native version is only a later candidate |
| Settings | P2-host settings store (G2, `magician.toml` in the browser) | `magican://settings` lands with Phase 2, not Phase 3 |
| Theme tokens | Roadmap names `theme-tokens.json`; the repo has `docs/components/unified-ui/theme-tokens.md` (the JSON file is **unverified**) | Feeds the ColorProvider mixer |

## Phase 3: fused and branded

| Lane | Agent | Scope | Native? | Repo and branch | Depends on |
|---|---|---|---|---|---|
| **P3-verbs** | X1 | Go · Do · Teach as an omnibox verb mode: a verb chip, and Tab cycles the verbs. Go is the normal omnibox. Do posts the existing chat-task start; Teach posts the existing `@tutor` start. Both attach the binding snapshot from P3-bind. | native #1 | fork `wt/p3-verbs` | P3-bind (snapshot API), P1-clients (run start), Phase 0 omnibox branding |
| **P3-bind** | C2 | The Thread binding. A minimal read-only `magican.browser` bridge on `magican://` pages only: `getBinding()` and `onBindingChanged`. The snapshot (URL, title, tab id, selection read at that moment via the P1-menus probe, and the tab's purpose) is taken only on an action: opening the Thread, choosing a verb, or right-click Ask. It is in the payload shape Magician already takes from the extension. No ambient tracking, no write methods, no gating on the page origin `http://127.0.0.1:3002`. | native #2 | fork `wt/p3-bind` | P1-menus (probe), P1-panel (host, `#tab=` grammar), P1-core (lane and URL policy) |
| **P3-purposes** | X2 | Tab purposes: `{kind: thread \| task \| lesson \| loose, id}` stored on saved tab groups (no new storage). Extends P1-core's per-task groups to Threads and lessons; other purposes fold into chips. Loose tabs are clustered by the local v2 embedder through Magician's API, and nothing leaves the Mac. Idle tabs are discarded with Chromium's discard. | native #3 | fork `wt/p3-purposes`; magician only if the clustering endpoint is missing (to confirm in the design note) | P1-core task groups, P3-bind (purpose in the snapshot) |
| **P3-pages** | A | The Loom (`magican://loom`: `ChatHistoryRail`, `HomeCrew` or `CrewRosterFrame`), the Thread (`magican://thread?bind=…`: `ChatPanel`, `FloatingComposer`, Talk/Code switch, model chip, `PlanModePane`; `ContextPill` becomes the binding row) and the feed as the NTP (`magican://feed`). These are route and layout shells over the existing components, plus the offline states. The fork side is a second side-panel entry (left-aligned Loom) on the P1-panel host, and the NTP override. | web | magician `wt/p3-pages`; fork `wt/a-p3-pages` (small) | P1-panel host, P3-bind (binding row) |
| **P3-theme** | A (tokens) and X1 (mixer) | `theme-tokens` (12 families × light/dark) feed a ColorProvider mixer, and the frame follows the theme's mode. Pages already wear the theme. The name and icons come from Phase 0; the rename to "Magican" happens when Tauri retires (D1). | branding | fork `wt/p3-theme` | Phase 0 branding (X1's lane), the tokens' source file confirmed |
| **P3-magician** | G1 | Magician side, only where the existing APIs fall short: accept the binding snapshot on chat-task and `@tutor` starts (if the extension's shape is not already accepted as is), and the loose-tab clustering read through the embedder. The design note lists each call with `path:line` and proves it is a reuse, not a new concept. | none | magician `wt/p3-magician` | P1-clients, P3-bind's payload shape |
| **P3-ask** | C2 (folded into P3-bind) | Right-click Ask opens the Thread bound to the selection. P1-menus already has Ask; this only routes it into the Thread host. | none | fork, with P3-bind | P1-menus, P3-pages |
| **Cover and review** | X3 | Swap reviews, and cover for any lane that stalls (rate limits, etc.) | | | |

G2 is not on a Phase 3 lane at first: P2-host and the Phase 2 settings bridge (`magican://settings`) carry on. G2 takes over P3-magician if G1 is still on P1-clients follow-ups.

**Phase 3 is done when** (roadmap acceptance):
- Go browses normally.
- Do on any page starts a task bound to that page.
- Teach starts the Tutor on that page.
- The Thread follows you across tabs, with the correct binding row.
- The Loom lists crew and conversations, and search works.
- A new tab shows the feed.
- A task's tabs group under its purpose and fold away when you leave it.
- The frame changes with every theme.
- Browsing works with Magician stopped: the Loom, Thread and feed show the existing StartupGate and NetworkStatusBanner states, and the Thread opens unbound when the bridge is unavailable.

### Added to Phase 3 (user, 2 Dec 15:25)
| Lane | Owner | What | Where | Builds on |
|---|---|---|---|---|
| **P3-tabs** | X2 (browser) + G1 (Magician tool) | **Magician can answer questions about, and manage, your windows and tabs.** A read-only `Magican.listTabs` on the control connection, returned only when a chat or agent question needs it (never polled): window, title, URL, group/purpose, active, audible, pinned, last-active. Private windows, Magician's own pages and secure-fill or quarantined tabs are excluded. **Actions:** switch to, close (with confirmation, and always for more than one tab), group/ungroup, move between windows, pin, find duplicates, bookmark. These are typed `Magican.*` tab methods on the control connection, user-intent only (from a chat request), with an undo toast for closes. Magician gets a chat tool ("what tabs do I have about X", "close duplicates", "group my research tabs"). No page content: only metadata (page content stays on the P3-bind explicit path). | fork `wt/p3-tabs`, magician `wt/p3-tabs-tool` | P3-purposes, P3-bind |

## Phase 4: the Wheel (v1)

| Lane | Agent | Scope | Repo and branch | Depends on |
|---|---|---|---|---|
| **P4-wheel-core** | X2 (moved from C2 21:10; C2 reviews, since it owns SD7) | Exactly one driver per tab, in the browser process: You, Magican, or Needs you. The input gate reuses C2's SD7 work (`user_input.{h,cc}`, `DidGetUserInteraction`, the `kFromDebugger` marker) to tell OS input from CDP `Input.*`. Your input while Magican drives takes the wheel: the agent pauses, it is not cancelled, and Resume hands it back. Agent input while you drive is refused with a typed "wheel held by user" error on `browser.sock`. The browser emits the existing HITL and escalation events (contract v1 `setLaneStatus`, `executionControlRequested`); the contract gets one error code and one status value, no new method. | fork `wt/p4-wheel` | P1-core, P1-overlay, P1-clients |
| **P4-wheel-ui** | X2 | Phase 1's overlay (cursor, status, Stop, Resume, Done, Keep trying) plus one native wheel indicator per tab. Needs you shows on the tab and in the overlay. | fork `wt/p4-wheel-ui` | P1-overlay, P4-wheel-core |
| **P4-handoffs** | G1 | Today's hand-off rules become wheel moves, with no new server concepts: "Finish sign-in ↗" and secure fill's "sign in yourself" become Needs you, and App Copilot's "a user click cancels the child" becomes "a user click takes the wheel". Needs you raises the existing "Waiting on you" feed card. | magician `wt/p4-handoffs` | P4-wheel-core, P3-pages (feed) |
| **P4-quiet** (user, 2 Dec 13:30; **scope narrowed by C1 17:10: native browser feature, not anti-detection.** Out of scope: UA or fingerprint spoofing, faking hardware or timing, CAPTCHA or bot-challenge solving, hiding from bot-disclosure requirements, testing against third-party detection services) | X1 | **Magician's own lanes leave no subtle automation signals.** Beyond what Phase 1 already does (no infobar, no `navigator.webdriver`, no debug port): move the reads and actions that leave CDP traces into **native `Magican.*` methods on `browser.sock`**, so the driver no longer needs the CDP domains pages can detect. That covers: a native page/accessibility snapshot, evaluation in an isolated world without the main-world `Runtime` domain events, native trusted input, and no injected main-world scripts or bindings. The driver (agent-browser's transport adapter) calls these instead of raw CDP. Other tools keep stock Chrome behavior. **Audit first:** list every signal (CDP side effects, injected worlds, sourceURL/stack tells, focus and visibility of tab-less lanes, UA and client-hint consistency, input timing). Verify with local detection fixtures at the signed checkpoint. | fork `wt/p4-quiet` (plus the agent-browser transport adapter) | P1-core, P3-bind's isolated runner |
| **P4-foreign** (user, 2 Dec 13:30) | X2 | **When an outside tool automates a tab, Magican shows it.** Any DevTools client that isn't Magican's own lane and isn't the user's own DevTools window (remote debugging port or pipe, an extension's `chrome.debugger`) puts a native "Another app is controlling this tab" marker on the tab, using the Wheel's badge slot, plus an accessible label. Chrome's own signals (infobars, `navigator.webdriver` under `--enable-automation`) stay exactly as upstream. It's an attach flag shown alongside the Wheel driver, not a fourth driver. | fork `wt/p4-wheel-ui` (follow-up slice) | P4-wheel-ui |
| **P4-regression** | X3, with C1 | The v1 gate: the extension is uninstalled and Tauri is gone, then a full regression pass of every existing feature. | test plans in `out/` | everything above |

**Not in v1:** remote wheels (Circle), and lanes with per-run storage.

**Phase 4 is done when** (roadmap acceptance):
- There is exactly one driver per tab.
- Your input pauses the agent, and Resume continues it.
- Sign-in, secure fill and App Copilot hand-offs all go through the wheel.
- Needs you shows on the tab, in the overlay and in the feed.
- The extension is uninstalled, Tauri is gone, and the full regression pass is green.

## Order and parallelism
1. **Gate:** Phase 3 lanes start when Phase 1 is near cutover (roadmap kickoff); design notes may be written earlier.
2. **First wave (parallel):** P3-bind (C2), P3-purposes (X2), P3-pages (A), P3-theme (A and X1). P3-bind's design note goes first, because P3-verbs, P3-pages and P3-magician consume its snapshot shape.
3. **Second wave:** P3-verbs (X1), once P3-bind's API is approved; P3-magician (G1), once the payload is fixed.
4. **Phase 4** starts after the Phase 3 test pass. P4-wheel-core's design note can start during Phase 3, since it builds only on Phase 1.

## Parallel tracks (not lanes in this plan)
- **Iroh:** m1 and m2 are merged into `meetable_bot` (30 Nov 23:44 IST, `45227529b`; every server runs an iroh endpoint by default). Still not built: reaching milestone 2 (`/magican/device-pipe/1`, `peer_key`, phone pipe) and join-and-share slices 3-6. The browser only shows peers through Magician's API. See `out/tunnels-iroh-setup-audit.md`.
- **R · Remote backend (optional):** server Magician plus a browser-owned relay helper (iroh transport only; the Edge client lives in the browser process) into `browser.sock`. Plan: "Setup split and remote reach (user decisions, 2 Dec 16:40)" below.
- **Ship:** single updater, signing and notarisation, and the Widevine, passkey and Safe Browsing applications. Any time after Phase 2.

## Open questions for C1
1. **P3-magician:** does Magician already accept the extension's contextual-assist payload on the chat-task and `@tutor` starts? If so, the lane shrinks to a check. G1 to confirm with `path:line` before it is staffed.
2. **Theme tokens:** which file is the source (`theme-tokens.json` is not in the magician repo; only `docs/components/unified-ui/theme-tokens.md` is)? A to confirm in the P3-theme note.
3. **Loom placement:** Chromium's side panel is a single panel per window. A left-aligned Loom plus a right Thread at the same time needs a second panel host, which may be new native work. If so, should the Loom be a pinned `magican://loom` tab or a toggle with the Thread in v1 (reuse first), with the second panel deferred to "native polish"?
4. **Binding bridge exposure:** the bridge is read-only and limited to `magican://` pages. Should it be a Mojo interface bound only for the `magican` scheme (C2's preference, not an origin check on `:3002`), and does C1 want X1's protected-worlds V8 work to cover it?
5. **Wheel error contract:** one new error code ("wheel held by user") and a `paused` lane status value in contract v1 §4. Do they fit as an amendment, or as a v2?

## Answers (C1 and the user, 1 Dec 22:30)
1. **P3-magician:** G1 confirms with `path:line` in the P3-magician note. If the payload is already accepted, the lane shrinks to a check.
2. **Theme tokens:** A regenerated `out/theme-tokens.json` in the A-design lane (`wt/a-design`, `7982194a28`). That is the source; A confirms in the P3-theme note.
3. **Loom placement (user):** **one side panel with a Loom/Thread switch** in v1. A second left panel is deferred to native polish.
4. **Binding bridge:** a Mojo interface bound only in top-level frames whose committed origin equals the browser's **validated** Magician UI origin (the same resolver as `IsMagicianUiUrl` and bindTab's policy). `magican://` is a display alias; the real origin is `http://127.0.0.1:3002` or a validated override. Lanes can't bind Magician UI tabs, so the V8 protected-worlds fence isn't needed for it.
5. **Wheel contract:** an additive v1.2 amendment (one error code, one `paused` status). No v2.

## Kickoff assignments (C1, 2 Dec ~10:30). Owners rebalanced because C2 is still on P2-02
| Lane | Owner | Note file | Base |
|---|---|---|---|
| **P3-bind** (Thread binding bridge, Mojo, validated UI origin; includes P3-ask) | **X1** (was C2) | `out/design-X1-p3-bind.md` | fork `int/dryrun-1` (X1's integrated dry run) |
| **P3-purposes** (tab purposes on saved tab groups, clustering via Magician) | **X2** | `out/design-X2-p3-purposes.md` | fork `int/dryrun-1` |
| **P3-pages** (Loom/Thread switch in one panel, Thread page, feed NTP, offline states) | **A** | `out/design-A-p3-pages.md` | magician X2's `int/dryrun-1` + fork small |
| **P3-theme** (theme-tokens → ColorProvider mixer; frame follows mode) | **G2** (mixer) + A (tokens) | `out/design-G2-p3-theme.md` | fork `int/dryrun-1` |
| **P3-magician** (confirm or extend payload acceptance on chat-task and `@tutor` starts; clustering read) | **G1** | `out/design-G1-p3-magician.md` | magician X2's `int/dryrun-1` |
| **P3-verbs** (Go · Do · Teach omnibox) | **C2**, second wave after P2-02 and P3-bind's API | later | |
| **P4-wheel-core** design note | C2, later during Phase 3 | later | |
| Reviews | X3 (plus the fixed reviewer table) | | |
Bases: branch new lane branches from the integrated dry-run tips so Phase 1/2 code is present. Fork: `int/dryrun-1` at its current tip. Magician: X2's `int/dryrun-1` last commit; the vendored agent-browser patch is unresolved there, so don't touch it. Record your base SHA in the note.

## Setup split and remote reach (user decisions, 2 Dec 16:40). Phase 4, part of v1
Source: `out/tunnels-iroh-setup-audit.md`. **Decisions:**
1. **Three-part split, adopted now:** **Server setup** owns all exposure (LAN bind, the iroh endpoint, the Cloudflare tunnel and Access, the webhook host) and runs on or for the server host. **Client setup** is this Mac and browser only, never tunnels. **Connect** picks a route from the server's published **reach document** (LAN, HTTPS or iroh), then does Edge pairing and sign-in. `engine_base_url` stays the only client switch.
2. **A local container binds to loopback by default;** LAN exposure is an explicit server-setup choice.
3. **iroh in v1 for both the phone and the Mac:** reaching milestone 2 (the device pipe) plus a browser-owned Rust helper on the Mac carrying Edge over iroh. iroh stays in the Rust core and helper, never in Chromium.
4. **Public callbacks** (webhooks, OAuth, public MCP): a **server-side Cloudflare tunnel is the default** (an optional server-setup step; clients never hold Cloudflare tokens). **A hosted relay/callback host of ours is planned for later** (Phase 5), for when we offer remote setups at our cost.

| Lane | Owner | What | Where |
|---|---|---|---|
| **P4-setup-split** | C1 Opus implementer (A out of quota ~6 days, 3 Dec 00:40; C2 reviews) | **Drop connect-route from the browser** (no Cloudflare API or connector tokens on the client). Split the setup WebUI into **"Run Magician on this Mac"** (server setup: install, container or native, exposure choices including an explicit LAN opt-in and the optional callback tunnel run server-side) and **"Connect to a Magician"** (choose a server, read its reach document, pair, sign in). The container publishes on **loopback by default** (`port_check.cc`, the compose publish). | fork `wt/c2-p2-02` follow-up, then `wt/p4-setup-split` |
| **P4-reach-server** | X1 (moved from G1, 19:00) | The server publishes a **reach document** (LAN, public HTTPS, iroh peer address) via `/devices/me` and the pairing exchange reply. Pairing stops depending on `MAGICIAN_MOBILE_PUBLIC_ORIGIN`. Filter `cloudflare-tunnel` out of client onboarding (`onboarding.rs` → `components_api.rs`). Remove the desktop and mobile surfaces from `remote-access` in `graph.yaml`. Connect code stops naming Cloudflare Access directly (vendor-neutral outer credential). **Reaching milestone 2, server side:** the device pipe `/magican/device-pipe/1`, plus `peer_key` on paired devices. | magician `wt/p4-reach-server` |
| **P4-iroh-helper** | X2 | A browser-owned Rust helper on the Mac linking `magician-iroh`, giving a loopback pipe to a remote server's device pipe. It's signed and nested like the desktop helper. The browser's C++ Edge client connects through it. Its key is **one per Mac**, held in the helper's Keychain item and bound at pairing. | fork helper bundle plus magician crate use |
| **P4-edge-pipe** | X1 | The Edge client accepts the helper's pipe origin (an explicit exception to `IsRemoteEdgeOrigin`'s HTTPS rule, only for the verified helper). The outer credential becomes vendor-neutral (the Access pair becomes optional headers from the reach document). | fork `chrome/browser/magican/edge/` |
| **P4-reach-phone** (**PARKED by the user, 2 Dec 23:10:** moves to the phase with the Linux and Windows adapters, alongside the mobile browser and UI/UX work; v1 is Mac plus server only) | A | Reaching milestone 2, phone side: the phone pipe through `magician-iroh` (UniFFI) in magios (and magdroid if in scope), plus connect via the reach document. | magician `wt/p4-reach-phone` |
| **Stale facts** | C1 (Sonnet helper) | Fix `how-it-fits.html`, `roadmap.html`, this file's open-questions lines and Magician `docs/plans/README.md`: iroh **is** merged (`45227529b`, 30 Nov). | plans docs |
Later (Phase 5): **P5-callback-relay**, our hosted relay/callback host for remote setups we run at our cost.

## OS capability seam (user, 2 Dec 18:55). Phase 4, part of v1
| Lane | Owner | What | Where |
|---|---|---|---|
| **P4-os-seam** | G2 (design and browser side), X2 (helpers), reviewed by C2 | **One OS-capability interface** for everything the browser and Magician need from the local OS: permission status and requests (TCC on macOS), accessibility and app control (AX/CUA, AppleScript), screen and window capture, input monitoring and synthetic input, notifications, the credential store (Keychain), speech and audio, Messages and other local data, launch-at-login and URL handlers, the tray or status item. Today's **macOS code moves behind it with no behavior change** (host gateway, helpers, credential, setup checklist). Each capability is a typed interface with a `Supported/Unsupported` answer, so other OSes can say no cleanly. No Windows or Linux code in v1. | fork `chrome/browser/magican/os/` (C++ interfaces) plus the helper and Magician side where they call OS duties |

## Cutover gaps from the magicutor audit (C1, 2 Dec 13:55). Must close before the Phase 4 regression gate
Source: `out/magicutor-audit.md`. **Tracker: `out/checkpoint/magicutor-tracker.md`** (every magicutor item, owner, gate, status). These are places where the browser doesn't yet enforce what magicutor or the extension does today. Each gets a design note first, then fixes with the usual review rounds.
| Gap | What | Owner | Order |
|---|---|---|---|
| **Gap 1** | **Native proof that a tab closed** for the secure-fill quarantine. Scoped `Target.getTargets` hides unattachable owned tabs, so "not listed" ≠ "closed" (fails open). The browser keeps the lane's closed-tab history and answers a native close-proof query. magicutor's `cdp_proxy.rs:163-940` history (778 lines) is deleted, not moved. Also check that `tab_quarantine.rs:1308` (`tokio_tungstenite`) can reach `unix:` at all. | G2 | after P3-theme fixes |
| **Gap 2** | **An ended run can still open tabs.** Between `closeLane` and `revokeLane`, `CreateTarget` checks no run state (`automation_session.cc:637-675`). `closeLane` must immediately refuse new targets and cut the lane's sessions, and `revokeLane` must close or ungroup whatever is left. | G2 | with Gap 1 |
| **Gap 3** | **MagicVault fills lose thread scoping.** Native uses the unscoped single-use grant. Add a **thread-scoped fill grant** (the run's lane scope, cookie-scoped), a contract amendment. | G1 (design), G2 (browser side) | after P3-magician fixes |
| **Gap 4** | Late popups (up to 60 s after a session ends) are closed, as the extension did. | X2 (moved 14:30) | now |
| **Gap 5** | **Edge remote CDP becomes a granted lane** on `browser.sock` (today it's unscoped `:3003` `/json/list`, with cookie reads). **User (14:40): kept in v1 and rebuilt natively, never disabled.** | X1 | after P3-verbs, before P4-quiet |
| **Gap 7** | (audit M2) The browser refuses a native capture when the window isn't focused (instead of Magician silently dropping the tab id, `browser_sock.rs:2414`). | X1 | with Gap 5 |
| **Gap 6** | **The sign-in viewer hand-off** (`browser_signin/handoff.rs`) gets a lane-scoped native path. **User (14:40): kept in v1, never disabled.** | G1 | with Gap 3 |
C2 reviews Gaps 1, 2 and 4 (its P1-core code). Gaps 1–3 block the regression gate; Gaps 5 and 6 block `:3003` removal.

## After v1: headless and other OSes (user, 2 Dec 18:55)
- **P5-headless:** Magican's own headless replaces Chrome for Testing. **The headless chain becomes Lightpanda → CloakBrowser → Magican**, where Magican means **both forms**: (a) on a desktop with Magican running, **tab-less lanes** inside the running browser (offscreen WebContents plus their own StoragePartition, promotable to a tab); (b) on servers or with no display (remote Linux, CI), a **headless build of our fork** (headless shell) with the same `browser.sock` policy and lane model. Chrome for Testing is removed. CloakBrowser stays for stealth and the Meet bot. Form (b) needs a **Linux build of the fork** (headless only), which is the first piece of the Linux work.
- **P6-windows:** the Windows adapter behind P4-os-seam (UIA, Windows Hello/Credential Manager, toast notifications, Graphics Capture, SAPI/Windows speech, etc.), plus the browser and Magician packaging for Windows.
- **P7-linux:** the Linux desktop adapter (AT-SPI, Secret Service/libsecret, freedesktop notifications, PipeWire/xdg-desktop-portal capture, etc.), plus desktop packaging. Its headless part arrives earlier, with P5-headless.

## After v1: Phase 5 lane (user, 2 Dec 12:50; revised 13:10)
| Lane | Owner | What | Where | Builds on |
|---|---|---|---|---|
| **P5-magicutor-lib** | C1 assigns at Phase 5 kickoff | **Narrowed after the audit (13:55): an extraction plus a delete.** 1. Extract `trace_capture` (minus its bridge code), `page_signals`, `trace_redact` and the trace/ambient types (about 2.4k lines) into a Magician crate with **no actix, bridge or `browser.sock` dependency**, since CloakBrowser and the Meet bot use `trace_redact` too. Merge the duplicate trace types into `api_mining::types`. Magician already links this code in-process. 2. Delete the rest of magicutor (about 7.7k lines), the extension, the `magicutor` binary and supervisor entry, and Magician's `:3003` client code (`magicutor_client.rs`, `magicutor_owner.rs`, `browser_choice.rs`, the `:3003` branches), but **only after Gaps 1–6 are closed**. 3. agent-browser stays a separate CLI (upstream plus transport); the secure-fill lens moves onto P4-quiet's native snapshot (browser-enforced). 4. No WASM, no cxx: the browser uses none of these types. Ownership tiers stay in the browser's `LaneRegistry` (a single authority); magicutor has no lease logic; the scope alias served only `:3003`. | magician `wt/p5-magicutor-lib` | v1, Gaps 1–6 |

## Scope note (user, 2 Dec 23:10)
v1 (Phases 3–4) focuses on **Mac plus server only**. Mobile work (the phone iroh pipe P4-reach-phone, the full paired-device route inventory over the pipe, the mobile browser lane) is **parked** and moves to the phase with P6-windows and P7-linux, together with the mobile browser and UI/UX work. A's approved P4-reach-phone design is kept for then.

## Added to Phase 4 (user, 2 Dec 23:30): P4-embed-cost-queue
**Owner:** a C1 Opus implementer. **Branch:** Magician `wt/embed-cost-queue`, from `wt/x2-desktop-embed`. **Spec:** `out/embedding-costs-queues-limits.md`.
- **Costs:** pplx v2 0.6b via OpenRouter priced at $0.02/M, with usage captured and real cost recorded in events, LLM costs and `/budget`.
- **Queue:** a dedicated `openrouter-embeddings` dispatch key, with the query lane ahead of documents. Self-hosted 8 / 600 rpm / 3M tpm; hosted 64 / 9k rpm / 20M tpm with per-tenant fairness.
- **Retries:** 429/402/5xx handled and `Retry-After` honored.
- **Batching:** up to 64 inputs per request.
- **Only changed content re-embedded** (mandatory).
- **Telemetry:** query-embedding counts.
- **Before a hosted multi-tenant launch:** get written capacity confirmation from OpenRouter enterprise.

## Phase 5 kickoff (user, 3 Dec ~17:40): code only for 6 hours, Claude-heavy
User rules: **no builds or tests of any kind for the next 6 hours**: write code, finish migrations and features, and do static reviews and fixes. Claude agents implement; X1/X2/X3/G1/G2 swap-review. **Mac plus server** only. All new branches cut from `int/v1` (fork `4fe1252b10`, Magician `fd5c6e6d0`).

| Lane | Implementer | Branch |
|---|---|---|
| P5-1 + P5-3 extract `trace_capture`/`page_signals`/`trace_redact` + types into a Magician crate; CloakBrowser and the Meet bot on the HAR path | C1 Opus | Magician `wt/p5-extract` |
| P5-2 delete magicutor, the extension, the `magicutor` binary, the supervisor entry and the `:3003` client (after P5-1) | C1 Opus | Magician `wt/p5-delete` (from `wt/p5-extract`) |
| P5-4 agent-browser thinned to upstream plus the transport crate | C1 Opus | Magician `wt/p5-agent-browser` |
| P5-5 move every `grantUnscoped` caller, then retire it | C1 Sonnet | fork + Magician `wt/p5-grant-unscoped` |
| P5-headless (a) tab-less lanes in the running browser (design first) | C1 Opus | fork `wt/p5-tabless` |
| P5-headless (b) the fork's headless shell for servers with the same `browser.sock` policy (design first) | C2 | fork `wt/p5-headless-shell` |
| Embedding v2 local runtime: optional MLX backend behind the sidecar contract (MPS stays default) | C1 Opus | Magician `wt/emb-mlx` |
| Post-v1 tracker: `operator_config.py` via `magician env get --literal`, the shell `upsert_env_*` multiline safety, the probe checked read | C1 Sonnet | Magician `wt/post-v1-env-tools` |
| Remote `acdf3b223` (setup consolidation, sponsored hosting agent37/boatdev, TUI installer removal) | C1 Opus | Magician `wt/remote-sync-v1` |
P5-6 and P5-7 wait for a caller (YAGNI). The wordmark waits for A.
