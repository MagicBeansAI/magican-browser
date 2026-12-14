# Packaged unified-ui

Welcome's code check stays local. The verified result for each selected
sign-in set is reused only for the same confirmed profile and principal in
the same live pairing. A new pairing clears the staged codes. Joining
without a matching verified code still enrolls for Magican-only access.

Run `npm run build:browser` in Magician's `ui/unified-ui/` directory. Set the
fork GN argument to its staged output before generating the browser build.

```gn
magican_browser_ui_assets_dir = "/absolute/path/to/ui/unified-ui/build-browser-assets"
```

Chromium includes the two staged files in its resource pack. The browser
serves the assets from `chrome-untrusted://magican-app`. `magican://home` and
the desktop New Tab route resolve to the packaged app. Exact assets are served
with their MIME types. Client routes use the SPA document, while missing
generated assets and API paths fail as missing resources. Only packaged
scripts and the hashes of inline build scripts are admitted by script CSP.
The exact packaged origin can reach the loopback engine and browser host
gateway without a Local Network Access prompt. Other origins retain their
existing policy.

In a non-official build, start Vite and launch the browser with
`--magican-ui-dev-url=http://127.0.0.1:5173`. The value must be an HTTP(S)
loopback origin with no extra path or credentials. The legacy
`--magican-ui-origin` switch is a non-official alias. The stored
`host_gateway.ui_url` setting is no longer a browser launch override. Official
macOS and Linux builds require staged assets and ignore both preview switches.

The packaged page uses the local engine at `http://127.0.0.1:3002` for scoped
HTTP requests, streamed replies and WebSocket sessions. The native browser
bridge still brokers a local password sign-in from the committed login page.
The offline screen still uses the loopback health check and its existing
recovery flow. Loading a packaged document itself requires no engine.

For native Mac password sign-in with an HTTP `localhost` engine selected,
the browser sends the login POST to the literal loopback address checked
by the native enrollment exchange or the managed IPv4 container publish.
The selected origin still identifies the session. When no address is
verified, or when changing the host would change the TLS identity, this
password path requires a literal loopback selection. A managed container
requires an explicit IPv4 API publish even when the selection is literal.

### Launch at login

The macOS Settings socket owner applies an explicit saved
`general.launch_at_login` at startup and when it changes. The browser registers
its main app with Service Management when it needs a new entry. It keeps an
entry already adopted by Desktop retirement and removes both its own modern
and legacy entries when the user turns the preference off. Missing or invalid
preferences leave the login setting alone. Changes apply while the browser is
running.

### Everyday Magic hosts

`--enable-features=MagicanEverydayMagic` enables the Everyday Magic Feed
and Ear mounts on the packaged regular-profile UI. The existing Magican
toolbar entry opens the side panel. Choose Ear in the panel's view switch.
When the packaged Composer floor owns chat, Ear opens in the floating Ear
notifier instead of taking right-panel width; if Ear is idle or the overlay
is unavailable, it opens Magican Settings `#browser` (macOS) or the
frameless `/everyday-magic` page (Linux) in a selected tab. A committed
`/everyday-magic/ear` or `/side-panel` document in the panel is closed out of
the panel on the floor, with explicit gestures handed to the notifier or tab.
The Ear's path is `/everyday-magic/ear`, outside the Thread binding path.

The packaged app and the configured local UI route old `/thread` and
`/side-panel/thread` addresses to the full Chat page with their query and
fragment. Chat uses its in-page composer when the browser bar is disabled.
Other websites keep their own routes.

When the packaged Composer floor owns chat, the context menu's writing
actions (Summarize, Rewrite, Shorten, Clarify, Reply and Summarize page)
use the same captured Ask as Ask about selection. The capture goes to the
one Composer bar with a fixed reviewed prompt for that action, such as
"Rewrite this selection", which only fills the draft and is never sent on
its own. Selection actions need a live selection. The prompt is at most
512 bytes with no NUL. The separate desktop Assist panel and its `actionId`
payload remain only on explicit legacy hosts.

When the packaged Composer floor owns chat, a draft-bearing Chat link
(`/chat?draft=`, `?new=1&draft=`, `?q=`) can hand its words to the floor
with `window.magicanHost.openFloorDraft(text)`. The browser admits the same
pages as `focusBar` (Home, Feed, `/chat` and `/t/<name>/chat`) in the active
tab of an active normal window with a regular profile, and the call consumes
the page's user gesture. `text` is the only argument: nonempty UTF-8, not
only whitespace, no NUL, at most 8 KiB. It becomes a Do draft in the floor
bar and is never sent; the person presses Send. The promise is true only when
the floor took the draft. On false, or when the method is missing, the page
keeps the words in its own composer. Any navigation of the page, including a
same-document address change, before the reply cancels the hand-off.
The method exists on Mac only. The draft rides the window's Feed-draft lease,
and on Linux that lease admits the verified profile grant only to native
browser-chrome callers, never to a page. So Linux does not publish
`openFloorDraft`, and a Linux Chat link keeps its words on the page.
With `MagicanEverydayMagicFrames` enabled, the Ear may frame the packaged
made-frame and video-frame documents. A made-frame may load `about:srcdoc`.
A video-frame may load the YouTube no-cookie embed for its own video ID.
The initial synchronous empty document is created by Chromium. The panel
denies subsequent `about:blank` navigations.

`/_magican/everyday-magic.txt` is a presentation marker for the current
document. It returns `feed` for Home or Feed and `panel` or `ear` for
the relevant document in the browser-owned Magican panel. Other documents
get an empty marker. The authenticated Magician session still governs all
offers and owner actions.

`MagicanEverydayMagicFrames` defaults off. With it enabled, the packaged
`/everyday-magic/made-frame` and `/everyday-magic/video-frame?v=…` documents
use the byte-pinned templates in `everyday_magic_frames/`. Resource staging
checks both SHA-256 hashes. The video response fills its ID and a fresh nonce.
Each wrapper sends its own engine CSP as the entire header, `no-store` and
`nosniff`, and omits `X-Frame-Options`. Invalid or disabled wrapper routes
fail as missing resources. The frameless `/everyday-magic` page and Ear
load from the Magician unified-ui bundle.

The made-frame posts ready after the enforced CSP violation from its
`blob:` child probe. The probe accepts Chromium's bare `blob` report and
`blob:` URLs. The host keeps the static offer visible until ready.
The inner `srcdoc` runs with `sandbox="allow-scripts"`. YouTube messaging
from `chrome-untrusted:` is unverified. A player that sends no messages
can play without providing playback signals.

### Consented per-tab audio capture

The Wheel strip names Magican when the current run pauses for the person to
sign in. The handoff copy points to the current tab and the existing Attention
confirmation without assigning the wheel to either actor.

On macOS, the active tab's native capture strip shows **Meeting notes** once
the engine accepts the capture and returns its meeting thread. The action
offers that thread to the packaged window's Quick Chat. The offer pins the
engine capture ID, tab document, navigation and current window authority.
The browser withdraws a pending offer if the capture or tab changes. If the
conversation is still warming up or cannot be opened, the same capture's
button offers **Retry meeting notes**. Pause, Resume and Stop still work
for the capture. Linux shows the capture controls without the Quick Chat
action while its browser floor has no matching authority.


The macOS capture strip's **Region** action opens the signed screen-region
picker from the active document in a verified Workspace. The helper reports
the selected region before it takes an image. The browser rechecks the
window authority, document and capture instance at selection, before upload
and before the HUD opens. The HUD's authenticated engine session must belong
to the same owner and Workspace. The tray's separate Region action keeps
using its configured session.

`BrowserView::StartListeningToActiveTab()` (from the This page or Ear
drop-down's **Listen to this tab** action) checks `EmTabHelper` admission,
then shows the first-use per-site disclosure in the native capture strip
("This tab's audio only. Notes go to the conversation, then to Notes", with
**Start listening** and **Cancel**) before starting one
`TabAudioCaptureSession` on that origin in this window session. The session
loops back only that WebContents' audio group through the Audio Service
(`CreateLoopbackStream`, never desktop audio or ScreenCaptureKit, and without
muting the tab), at 16 kHz mono PCM16, delivering chunks to the UI thread on
its captured task runner. An audio interval fences PCM delivery and retiring
the stream invalidates its outstanding factory reply. The engine session
keeps its own lifetime through Pause and Resume. It starts a `capture: "client"` meeting session via
`POST /api/magician/v2/meetings/listen` (refusing `reused` sessions owned by
another tab) and pushes chunks to
`POST /api/magician/v2/meetings/{id}/audio?channel=primary&seq=…`, which feeds
the engine's meeting transcript sink. Start and Resume enforce the profile
grant, No-AI tab/site rules, and the Everyday Magic denylist; revocation stops
the tap even while paused. Pause drops queued audio and the partial PCM
buffer. Stop works while a navigation is pending if the capture still belongs
to the current document. Stop, cross-document navigation, tab discard/detach,
and tab close end the stream and keep the start-and-cancel handshake alive
until any in-flight `/listen` reply is answered and stopped. The tab's REC chip follows
active recording (not paused state) and keeps its slot beside a competing
driver, while the native capture strip and Ear notifier reflect the same
`EmTabHelper` state.

The tab deck shares its native one-shot reservation with the packaged motion
lease for the same browser window. The packaged app reports its visible
moment count to the browser-owned window route. The browser resolves the
committed document, reports the native count and supplies the canonical
session window ID. The count expires if the source retires or stops reporting.

The horizontal tab deck borrows the compositor clip only while its height
animates and restores the previous clip before the final page layout. A
deferred Loom fold keeps its old reservation only within the current page
budget, including after a window resize or a change to the other rail.

The Personal Tutor Draw cue in a signed Workspace is presented by that
window's Composer document. Each sample verifies the same live Workspace
grant, tab and document. The cue remains a visual Stage lesson and has no
route to the global HUD, Wheel grant or Tape.

A Wheel peer's name and driver color follow the admitted tab snapshot.
A handoff involving a peer never paints the local cursor with the peer's
color. Peer pointer positions require their own verified document source.

A fresh Workspace sign-in set uses its authenticated roster's sync profile ID
only after the new window grant verifies the current Workspace generation,
sign-in set and this Mac's membership. Older engines that omit the roster ID
still need the matching generation on both the Workspace and sync profile.

For a fresh signed-out set, Devices & sync shows “Sign in again on this Mac.”
Before the sync transport starts, the status-only response requires the
fresh-apply preference and the exact sync profile from the authenticated
Workspace roster. The pending status exposes no sync types or actions.
The verified live-status path carries the same cue until the native
passphrase service confirms the first apply.
