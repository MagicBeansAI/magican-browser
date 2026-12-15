# Magican desktop Welcome

The macOS browser embeds the standalone unified-ui bundle from
`ui/unified-ui/build-desktop-welcome/`. Set `magican_welcome_assets_dir` to
the absolute directory containing `index.html`, `welcome.js`, and
`welcome.css`. The regular-profile alias is `magican://welcome`, backed by
`chrome://magican-welcome/`.

Chromium's first-run sentinel schedules Welcome for the initial profile.
That same prepare reserves the one-time `?new-desktop=1` marker for
Welcome's Finish navigation. The new Feed tab keeps the browser-import
offer and can store Lite for a workspace without a display preference.
New Tabs opened during setup and Browse for now leave the marker for Finish.
The pending display is saved separately, so a background launch can hand
off to the first normal browser window in the same process or after a
restart. Showing the packaged window completes the display state. Setup
progress belongs to the setup engine. Headless, test, app and kiosk paths
skip automatic display. Settings → Appearance → Welcome to Magican can
reopen the frameless window. Browser import opens in a separate tab. When
Safari's direct import relaunches Magican, the restored tab can return to
the initiating profile's Welcome. The return checks setup readiness before
showing Bring your stuff, including if Welcome has already been reopened.

Non-official debug builds can open the Vite preview with
`--magican-onboarding-dev-url=http://127.0.0.1:5173/`. The preview accepts
literal loopback URLs outside the configured live Magician UI origin.
It uses a separate off-the-record context and receives only fixture data
from the bundle. Its WebContents receives no production Magican document
bindings. The navigation throttles keep it on its own origin, and popup
creation is blocked.
Other builds ignore the flag. Welcome uses the shared theme font stacks and
embeds the existing native font assets. If a face cannot load, the same
stack falls back to the system font.

The generated page exposes `window.magicanWelcome.setup` with the same
`getSnapshot`, `plan`, `command`, `continueStep`, and `watch` interface as
the unified-ui `SetupClient`. The native boundary admits the active main frame
of the dedicated packaged window and checks the operation and typed payload.
The credits account action opens only the Google authorization URL returned by
the local setup engine. Welcome shows the approval code, keeps the authorization
URL out of the renderer, and requests one owner-verified restart after the engine
saves the credential. Setup can then resume from its persisted snapshot.
The `speech` port attaches one visible composer to the same document. The
mic button consumes a user activation and a held Left Option must come from
an AppKit event in the key Welcome window. Both use the signed local speech
helper, which checks microphone access on capture. A short tap leaves the
mic idle. The renderer receives only the released capture's transcript.
Removing the composer, moving focus away or closing the window cancels
capture. The port does not register a wake phrase or start background audio.

The `voicePreview` port uses the same signed helper connection for local voice
status and synthesis. The active packaged main frame must consume a user
activation to enable an individual preview target. The browser exposes up to
four installed English voices and accepts a bounded caption and one of those
voice IDs or the system default. It plays synthesized audio in the browser
process and emits playback state for the current request. An explicit stop
matches both the preview target and request IDs. A new sample, mute,
microphone capture, focus loss, scene exit or document teardown stops active
audio and cancels pending work. The preview does not request microphone access.
The separate Apple Speech executable is built for macOS 14 and later.
The UI keeps captions usable on systems where the helper cannot run.

The `firstDrop` port serves the Welcome First Drop. `status` reads the Drop
for the admitted setup scope from the selected loopback engine and adds
opaque offers for the profile's open http(s) tabs that allow AI context:
`page_offer_id` for the front tab and `tab_offers` (`offer_id`, `title`,
`site`, at most 12) for the Compare these tabs starter. An offer names one
tab document at one URL and lapses when the tab navigates or closes. `submit`
consumes a user activation, accepts one offer or two to four chosen offers,
and binds each to its exact current document before sending only `{url,
title}` pages with the request. A tab that changed or turned off AI context
is refused only after the engine reports this request unadmitted; an
admitted request returns its receipt. `open` consumes a user activation,
re-reads the receipt and opens its task in Work. `connectedApps` forwards
`GET /server/setup/{setup_id}/first-drop/connected-apps`. Receipts reach the
page with their known fields only.

The `finishWelcome` port records Finish on the engine (`AU3.first-days.25`
and `.26`). `complete` and `reconcile` each take the same Drop `scope`, the
page's own `request_id` and, after a Drop, its `task_id`; nothing else is
admitted. Both consume a user activation and share the Drop write guard, so
one Finish or Drop write is in flight per Welcome document. The browser never
retries. A retry is the page's next click with the same `request_id`, which
the engine replays with the first timestamp. `complete` sends the request to
`POST /server/setup/{setup_id}/finish`. `reconcile` reads
`GET /server/setup/{setup_id}/finish?scope_id=…&request_id=…[&task_id=…]`,
which also fences an unfinished request. Both use the First Drop route
fence, loopback origin and stored administrator session. Only a `200` receipt
for this exact scope, request and task reaches the page, as
`{scope, request_id, task_id?, completed: true, completed_at}`.
`reconcile` may also answer `state: "not_committed"`; `complete` reports that
as `not_committed`. `scope_changed` (engine `stale_setup` or
`scope_changed`), `setup_not_ready`, `first_drop_changed`,
`idempotency_mismatch`, `unauthorized`, `forbidden` and `invalid_request`
keep their codes. Any other reply, or none, is `finish_outcome_unknown`.

The explicit permission stub returns unavailable. The standalone onboarding
preview continues to use its fixtures.

## Appearance

The dedicated Appearance step previews Light, Dark or Auto before writing
anything to the profile. Continue or Save writes the same profile preference
used by This Mac Settings and the browser frame. Both native pages observe
profile and system changes so Auto previews and saved values follow the
same authority. After confirming Auto,
the browser's theme service resolves the saved family on OS changes and
updates existing Magician documents through their admitted theme bindings.

For the Decision Engine setup step, `continueStep` may carry the bounded
`decision_provider` payload. The native bridge sends it only to the current
loopback engine with the browser-owned setup session. The selected engine
authorizes the setup revision and provider. Replies expose status and
provider choices without key values.

The Own Reach registrar guide can read the selected Cloudflare zone through
`setup.readRegistrarZone({ token, zone_name })`. This is a gesture-bound POST to
the selected loopback engine's administrator-only Cloudflare token preflight.
It sends only the zone and the candidate read token, holds neither in the
browser broker, and uses the same document and engine-route fence as setup.

The own-Reach recovery action in the Welcome progress sheet uses a dedicated
native `setOwnReachOff` call. It forwards the current engine, setup, revision
and idempotency key through the browser's administrator session to
`POST /server/setup/plans/reach/off`. The handler requires the same live
Welcome document, current loopback engine and user activation as other
setup commands.

The plan's Change and Reset controls (`AU3.onboard.11`) use three setup
methods. The page feature-detects them and hides the controls without them.
`welcome_plan_bridge.cc` checks each payload against the engine's input shape
and rejects extra fields. All three need a current `setup_id` and forward
through the same administrator session, loopback origin and route fence as
`plan`.

- `updatePlanPiece` edits one displayed piece. It takes the four `SetupWrite`
  fields plus `piece` (`ai`, `memory`, `local`, `reach`), `state` (`on`,
  `off`, `plus`) and an optional `source` (`credits`, `local`, `byok`,
  `linked`, `magican`, `plus`, `own`, `off`), and posts them to
  `POST /server/setup/plans/pieces`. Like `plan`, it does not consume a user
  activation. The engine decides whether the combination is editable and
  re-validates the revised plan. A `200` snapshot passes the usual snapshot
  check.
- A whole-plan reset is destructive, so it stays the engine's two-step
  contract and the bridge has no one-step reset. `requestPlanReset` sends only
  `engine_id`, `setup_id` and `expected_revision` to
  `POST /server/setup/plans/reset/request`. The engine stages a one-use token
  bound to that revision and changes nothing. Only
  `{reset_confirmation: {token, setup_id, revision, expires_at}}` for the
  requested setup and revision reaches the page. `confirmPlanReset` takes the
  four `SetupWrite` fields plus that `token`, consumes a user activation like
  other setup commands, and posts to `POST /server/setup/plans/reset/confirm`.
  The engine redeems the token and resets the plan in one transaction. A
  missing, expired, used or stale token is `409 stale_revision`, and the
  accepted plan stays as it was.

The progress sheet's **Empty Magican's download cache** action, shown also
while the private-memory download is paused on a full disk
(`AU3.onboard.104`), uses `setup.reclaimCache`. It accepts only the four
`SetupWrite` fields with a current `setup_id`, consumes a user activation and
forwards them through the same administrator session and route fence to
`POST /server/setup/{setup_id}/download-cache/reclaim`. A `200` setup snapshot
passes the usual snapshot check. The engine's `409 installer_busy` and
`503 reclaim_unavailable` keep their codes for the page; `409 stale_revision`
is the usual setup conflict. The engine removes only pip's disposable caches,
so Resume continues from the verified bytes.

## Join your Magican

`window.magicanWelcome.join` carries the ten-method JoinHost contract from
designs/profile.html §5 (`findEngine`, `checkApproval`, `readSyncBinding`,
`confirmSyncBinding`, `submitCode`, `loadWorkspaces`, `bookmarkSets`,
`bookmarkChoice`, `finish`, `setUpNew`). The packaged page passes it through
the `isJoinHost` gate before mounting the join flow; the bridge also exposes
the same frozen host as `window.magicanHost.join` and fires
`magicanhostready` for the standalone `/join` route. The binding ops reuse the
paired-offer fetch and require the page's sign-in set and profile id to match
the stashed offer exactly; `submitCode` verifies the code over the device pipe
and never stores or forwards it. `bookmarkSets` reads only the local
workspace-profile mapping — a profile whose bookmark model has not loaded,
or a mapped profile that failed to load, rejects the read
(`bookmark_sets_unavailable`) instead of reporting "no bookmarks" — and
`bookmarkChoice` reuses the staged bookmark
merge. `bookmarkChoice` and `finish` are one confirmed join operation: the
choice does not consume the transient activation, so the Join button's
gesture settles the enrollment at `finish`. `finish` enrolls the target
sign-in set through the pipe route: a set with no local mapping is created
fresh (the workspace switcher's creation path); with a verified code it
installs the verified key before any restart and settles the staged join
before reporting applied, and without one it admits membership against the
exact confirmed binding (`join-verified`), so the passphrase glue keeps
bookmarks, tabs and passwords off until a code joins later. `finish` never
reports `applied` without that settlement: a lost target profile replies
`sync_unavailable`, a pending record that drifted from the staged join replies
`wrong_sign_in_set`, an unreadable bookmark model replies
`bookmark_sets_unavailable`, a target still holding local bookmarks
replies `bookmark_choice_required`. The verified code-free finish is the
one membership-only completion: resumed after the restart, it reports
`applied` only at the exact staged join (pending record intact, enrolled
route is the staged pipe), because the passphrase glue keeps the encrypted
types off until a code joins later. A resumed finish that cannot be matched
to the staged join exactly replies `sync_unavailable` — each refusal
retryable, never completion. Workspace listing
(`loadWorkspaces`) asks the engine for the principal's workspace rows
(`GET /api/magician/v2/browser-sync/join-workspaces`) and fails closed until
the engine serves them.
