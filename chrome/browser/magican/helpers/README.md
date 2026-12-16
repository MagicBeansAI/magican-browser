# Magican desktop helper

An ordinary packaged Mac browser starts its embedded
`Contents/Helpers/Magican Desktop Helper.app` when present. The idle worker
serves foreground Welcome and Lite dictation. A saved `magician.toml` also
arms the Option hold, a voice note, live PTT, or wake: handedness follows
`general.quick_overlay_gesture`, `voice.voice_mode` selects a note or live
hold, and `orb.wake_enabled` selects the wake duty. Inline tables and dotted
keys for those sections are read. The helper accepts one duty, so a saved
wake phrase keeps the Option hold and does not also record a note. While
that duty is not in a session, foreground dictation borrows its microphone
lease and the duty takes the lease back afterwards. A missing or empty file
stays speech-only. The launch re-reads the file every two seconds and
restarts that attempt when the arming changes. `orb.armed_on_battery` is
applied to the running wake listener. This Mac can suspend the Option tap
while a shortcut is captured, mute assistant playback for Tutor audio
focus, and run a three-second recording test when the helper holds a voice
lease and no note or live session is active. It does not open a helper
window or the desktop duty queue. Capture and permission prompts require a user
gesture. Windows, the duty queue, and an explicit checkpoint duty still use
`--magican-desktop-helper`. An explicit checkpoint voice duty keeps exclusive
use of the microphone. The helper is an accessory application with
the signing identifier `ai.magicbeans.magican.desktop-helper`. The browser
must match the build's `MAC_BUNDLE_ID` and have the same Apple Team and
certificate class. The helper is signed before the outer browser bundle.

The browser launches the installed application through Launch Services. The
IPC path is unique to each launch inside the login user's private temporary
directory. An exclusive lock lets one browser hold the listener at a time.
Each side checks uid, the expected PID in the connection's audit token, and
the live peer's signature. The browser then shares its already-locked file
descriptor with the authenticated helper. The helper keeps that reference
until process exit. The browser also keeps its reference while a launch is
pending and until the returned application is confirmed dead.

Protocol 1 carries a JSON object followed by a NUL, with a 64 KiB frame cap.

| Message | Fields |
|---|---|
| Request | `v`, positive `id`, `method`, object `params` |
| Success | `v`, matching `id`, object `result` |
| Error | `v`, matching `id`, object `error` |
| Event | `v`, `event`, object `params` |

The browser sends `hello` and waits for its reply and the helper's `ready`
event. Periodic `ping` requests detect a stuck or disconnected helper. Launch
and I/O have deadlines. Failure retries between one and thirty seconds, with
the initial delay restored after a stable session. Typed events can arrive
between or during requests. They do not consume the outstanding reply.
Browser shutdown sends `stop` and allows 750 ms for cleanup and exit before
force-terminating the tracked application. The helper also exits if it stops
receiving heartbeats.

## Helper permissions

The signed accessory reads its own microphone, Accessibility, and Screen
Recording grants. The voice bridge reports those reads through
`helper.permissions`. The speech child reports speech recognition through
its own status request. The HUD checks Screen Recording before hiding and
checks again when it captures the previously frontmost process. The voice
bundle links the microphone request through a helper-only target. The
authenticated voice handler checks the active lease and duty before it calls
that target.

The accessory implements the shared OS permission, capture, notification, and
speech/audio types using its own macOS APIs. The speech adapter locates the
bundled Swift child and owns the optional Rust audio handle. The existing
workers launch jobs, enforce leases, and move replies. The Swift child still
reads its own speech permission and keeps its own recognition and synthesis
lifetime. Notification presentation stays in the existing AppKit panel.

## Desktop window checkpoint

On an ordinary bundled browser launch, the supervisor starts the signed helper
without the checkpoint switches. Production desktop duties activate when the
saved host-gateway setting permits them and the retirement owner markers name
the browser. The notch orb additionally requires a serving browser-owned host
gateway; when that narrower condition holds before full production ownership,
the helper may show the notch alone. Its saved orb setting can select an
attention-only presentation. Without the ownership and settings gates, the
helper does not claim the production desktop duties; without a serving,
browser-owned gateway it does not show the production notch (`supervisor_mac.mm`,
`ReadPreferenceActivation` and `Supervise`).

The checkpoint switches remain a developer override, independent of those
owner markers. For a signed checkpoint, close any competing desktop window and
explicitly select the helper window with
`--magican-desktop-helper --magican-desktop-helper-window=<label>`.

| Label | Signed document | Native window |
|---|---|---|
| `overlay` | `/hud` | Floating HUD, with an in-place expanded mode |
| `draw-overlay` | `/draw-overlay` | Level 102. Passes clicks through except on the Tutor blackboard, coach card, visible depth controls or Test me. Takes keyboard focus only on the blackboard or for a clicked text field on the card |
| `contextual-assist` | `/contextual-assist` | Floating chip or expanded menu anchored near the cursor |
| `notify-overlay` | `/notify-overlay` | Level 103, bottom-right, transparent and click-through when hidden |
| `screen-region-picker` | `/screen-region-picker` | Floating selector over one display |
| `magician-notch-orb` | `/orb` | Nonactivating status panel at the right bezel |
| `notch-attention` | `/attention?native_attention=1&notch_attention=1` | Nonactivating status panel next to the orb |

The helper loads each selected page from `magican://desktop-helpers`. In
Magician's `ui/unified-ui`, bundle the helper UI with
`VITE_MAGICAN_HELPER_BUILD=true npm run build` and the notch orb with
`npm run build:helper-orb`. The orb sources moved there from the Tauri
Desktop app; its `desktop/dist` is no longer an input. Stage the full
outputs in a fresh directory, with `build-desktop-helper/` under `ui/` and
`build-helper-orb/` under `orb/`.
Set GN's `magican_helper_assets_dir` to the staged directory's absolute path.
The directory is copied into the helper's signed resources. Leave the GN
argument empty for a transport-only build. Replace the staging directory by
using a new path for each UI revision so the bundle copy is regenerated.

The menu and This Mac report when an ad-hoc build cannot authenticate the
helper. A signed bundle still needs a serving browser-owned host gateway and
the packaged window assets. Screen shortcuts are registered only for available
capture actions. Option hold also needs macOS event-tap access. After the
user grants access, the ordinary supervisor retries a missing tap without
requiring a change to the saved gesture.

Changing the saved Orb visibility refreshes its helper window on the next
supervision heartbeat. With the ambient Orb off, the notch is attention-only
and appears for pending questions and active runs.

For the Attention checkpoint also provide
`--magican-desktop-helper-server-origin=<selected Magician origin>` and
`--magican-desktop-helper-attention-url=<origin>/attention?native_attention=1&notch_attention=1`
as separate, quoted launch arguments. They must have the same scheme, host
and port. Plain HTTP must be loopback. The admitted URL identifies the
selected app. The webview mounts the signed local Attention document.

The custom scheme serves the label's document and its matching asset tree.
Navigation and invoke both check the main frame and exact route. The bridge
accepts the window's local lifecycle commands and event subscriptions.
The package blocks network requests, child frames, WebKit media capture and
file panels. The browser owns backend calls and credentials.

Each committed surface document carries `data-magican-ambient` on its root:
`running` only while the browser presents the label, the lease wants it shown,
the panel is ordered in and AppKit reports it unoccluded; `paused` otherwise.
The panel's occlusion notification, show, hide and navigation commit refresh
it, and a new navigation clears the last value. While `paused`, the bridge
holds every CSS animation in the document on its current frame, because these
documents do not all load the main app stylesheet. Reduce Motion and the
Full, Calm and Still level stay with the document's own motion rules. The
browser-window counterpart is the theme state in `../theme/README.md`.

### Window messages

These are requests on the authenticated browser-to-helper channel. Each
uses a `label` and a browser-issued `lease`. A live lease is exclusive per
label. The helper releases all windows on session loss.

- `surface.acquire` reserves and opens the label. An optional `display` is a
  CoreGraphics display ID. Draw requires an `owner` of `stage` or `tutor`.
  Notch Attention also requires `server_origin` and `attention_url`.
- `surface.present`, `surface.hide` and `surface.release` affect only the
  matching lease. Releasing destroys the webview and subscriptions.
- `surface.status` returns visibility, the display ID, AppKit frame in
  desktop points, backing scale, and any completed region rectangle. The
  rectangle uses display-local pixels from the top-left. It contains
  geometry only.
- `surface.blackboard` takes `enabled` for a visible Tutor draw lease.
  The capture of input expires after 15 seconds unless renewed. Closing,
  losing key focus or changing the selected display releases it.
- `surface.state` carries the label, lease and new state on visibility changes
  and navigation failure, including when the helper dismisses a window itself.
- `surface.event` takes an allowlisted event name and payload. Draw shapes
  use the existing Svelte model coordinates. The producing lane retains
  normalization from screen and capture coordinates.

### Screen and notification duties

Screen Ask, Region, Clip, and Watch register their saved Desktop chords while
the signed helper duty queue has an engine session. The region picker opens on
the cursor display and captures its validated rectangle locally after it
hides. Ask captures the local main display. Both use the signed helper's
Screen Recording grant and send the supplied PNG to the configured engine.
Clip and Watch use the engine's owner-checked routes. The helper receives
only the staged attachment or observation reference. `screen-ask-capture`
notifies the HUD, which claims the exact capture via `take_screen_ask_capture`.
A newly mounted HUD can take the pending capture without an event.

The hidden notification surface has its own lease and can run with the Orb
closed. Its initial preference comes from `general.notifications_enabled`.
The supervisor sends changes to the signed surface. Muting hides the panel
while the publisher and badge remain eligible to run.

The signed checkpoint covers loaded pages, wrong-label and wrong-origin
rejection, native levels and focus, stale leases, mixed-scale displays,
region cancellation, and shutdown with a blackboard open. For Assist, expand
the chip and open the menu from the browser, then select Generate in the
expanded menu while the browser stays frontmost and its source window stays
key. Clicking an editable guidance field gives the non-activating panel
keyboard focus for text entry. Verify that leaving the field or closing the
panel returns keyboard focus.

The Draw panel lends keyboard focus the same way for the Test me answer on
its inline check card. After a trusted click, the signed document sends
`set_draw_text_input` with `editing`. It is `true` only for an enabled text
field. The helper admits key only while a Tutor or Stage lease is visible,
the blackboard is closed, a card rectangle is published and the pointer is
on that card. A later click elsewhere on the page, the field being removed
or disabled, the card rectangle clearing, the panel losing key, or hiding
returns keyboard focus. So does Tab or Shift+Tab once focus settles off the
card. Focus on Check or another control on the card keeps it. While a
pointer is down, the finished click decides, so the panel is not reordered
mid-click. At the checkpoint, type an answer and press Enter. Type a wrong
answer and click Check. Then click the desktop and confirm that keys go back
to the previous app. Click the field again, press Tab to Check and confirm
Enter still answers. Then press Tab until focus leaves the card, type, and
confirm the keys reach the previous app. Repeat from the field with
Shift+Tab, past the close button.

The signed Assist document asks the browser for workspace personalities when
its menu opens. Save to Notes sends a native selection ID. The helper looks up
the selection and retains the same capture ID if the acknowledgement is lost.
The browser's engine session authorizes both operations, and only the current
helper lease can receive the result.

The signed Assist surface sends the selected Generate action over the helper
channel. The browser's context menu pins the foreground tab and the clicked
frame before it opens the helper. The host open redeems a one-time browser
token and attaches the verified menu state and selected or field text to the
helper presentation. Ask Magican about this page can pin a document without
selection or a focused field. Generate rechecks the pinned document and uses
the selected engine's catalog to decide whether to capture a screenshot
through Gap 7. The browser submits the writing request with the current
engine session and returns its result to the same presentation. Closing the
menu or disconnecting the helper invalidates the presentation. Insert and
Replace pass the same presentation ID back to the helper. A different or
missing ID on a tagged panel stops the insert before the focus check.

At the signed checkpoint, rewrite a selection in a child frame, shorten text
in a field, and summarize a page with nothing selected. Confirm that
navigating the clicked frame or switching to an unrelated app before
Generate refuses the request.

## Draw and HUD capture checkpoint

Select `--magican-desktop-helper-duties` with the existing helper switch.
The helper reports readiness after loading the signed draw and desktop
payloads. The browser can route draw, draw status and assist-open through
the signed connection after the host gateway's per-route cutover. Tauri
serves all three routes before that gate. A disconnected helper resolves
queued work as unavailable without replaying it against a later lease.
Periodic checks compare the configured engine and existing login session off
the supervisor loop. A change closes the signed connection, clears pending
work and releases its surface leases before a new helper attempt.

Draw uses the shared Rust geometry and reveal timing and the existing AppKit
draw window. Draw and Assist open lazily under a dedicated lease. Assist
honors the browser's enable and excluded-app settings. Window ownership
remains exclusive with manual surface checkpoints.

For the HUD, also select the `overlay` window. The supervisor binds that
lease to the configured engine and the origin-bound login session. The
browser rechecks the engine and the credential revision before staging
pixels. The signed helper adds the acquired HUD lease to each chunk and
refuses completion for a different lease.
The attach button is available when the stager is registered. It hides the
HUD briefly and uses ScreenCaptureKit to capture one foreground window on
macOS 14 or later. The helper checks its own Screen Recording grant and
restores the HUD on success, failure or timeout. Setup reports this grant
under Magican Helper. The image moves in bounded chunks on the signed
connection. The browser uploads it to the selected engine and returns only
the staged attachment metadata to the HUD.

Screen Ask and Region register only when the signed helper reports macOS
display capture support and its own Screen Recording grant, and the browser
has a capture stager. They capture the local display and keep a request ID
through chunk receipt, staging and native HUD admission. A newer request,
picker cancel or HUD dismissal prevents a late result from reopening the
HUD. A failure for the current request shows a short native notice without
taking focus. Clip and Watch retain their independently available engine
recording controls.

## Voice and capture checkpoint

Stage the same-architecture `libmagican_helper_voice.a` from Magican's
`magican-helper-voice` package, the universal `libvosk.dylib` and
`vosk-model/`, and the unchanged `magician-macos-speech-helper.bin`. The
Package is the standalone crate `native/helper-voice`; build it with
`cargo build --manifest-path native/helper-voice/Cargo.toml --release`, or
let `scripts/build-browser-helpers.sh` build and stage all of it. Provision
Vosk first with `make setup-helper-vosk` in Magician: it writes
`native/helper-voice/vendor/vosk/libvosk.dylib` and the runtime-root model.
Neither is under `desktop/`, so the helper's inputs do not depend on the Tauri
tree. Set `magican_helper_voice_dir` to that directory. The signer signs the
two nested executables before the accessory app and signs the accessory app
before the browser.

Tauri owns production duties. In a signed checkpoint, select a duty with
`--magican-desktop-helper-voice=wake|ptt|speech|playback` in addition to
the helper switch, after enabling the matching duty for the helper in the
checkpoint. The default launch opens no audio devices. For wake, an explicit
`--magican-desktop-helper-wake-phrase` arms Vosk only with a pre-existing
microphone grant. For Speech, also select `magician-notch-orb` as the
checkpoint window, hold Option to record, then release to transcribe.
`--magican-desktop-helper-right-option` selects the right-hand key. The
browser tap transmits only typed hold, release and cancel gestures. Neither
a status read nor an initial lease can open a consent dialog.

Live PTT opens only if the browser has registered a selected-engine
`BrowserVoiceTransport`. The provider owns the allowlisted HTTP session
operations and the authenticated WebSocket. The helper sees a lease,
control, bounded 24 kHz PCM and playback data. Builds without that provider
can check local voice duties while Live PTT stays inactive. The signed
checkpoint needs the combined provider before enabling that duty.

The supervisor requests `helper.permissions` on the authenticated
connection. Microphone, Accessibility and Screen Recording come from
status-only preflights in the helper. An asynchronous `helper.permissions`
event from the Swift binary's `status` operation supplies Speech Recognition.
The browser clears the snapshot when the helper connection ends. These
reads neither acquire a media lease nor call an authorization entry point.

## Host gateway speech

Group 2 exposes `GET /host/speech/status`,
`POST /host/speech/transcribe`, and `POST /host/speech/synthesize` in the
browser gateway. The existing host-token check applies to each route. The
gateway forwards each route to Tauri until its individual checkpoint passes.
Both POST requests retain the 40 MiB body ceiling.

The browser transfers an anonymous read-only request file and a separate
write-only response file after the helper acknowledges `speech.prepare`
on the signed connection. Only the two local descriptors cross that step.
`speech.poll` and `speech.cancel` use ordinary bounded control frames.
Status uses its own slot and the Swift binary's quiet status command.
Transcription and synthesis each have a separate slot with one waiter for
up to two seconds. The supervisor sleeps until input arrives or a scheduled
poll is due. Temporary unavailability returns HTTP 503 with `Retry-After: 1`.
A confirmed disabled gateway or missing installed Swift binary remains a
completed status result.

Magican Helper launches its installed Swift Speech executable. The HTTP
caller supplies audio or text and optional speech settings. Input audio or
text and synthesized WAV output use owner-only files in a private temporary
directory. The Swift executable watches its immediate helper parent.
Transcription uses Apple Speech's
on-device file path. Synthesis returns WAV bytes in the existing JSON
envelope. Caller disconnect, deadline and browser shutdown cancel work.
A replacement can start while the prior child is being reaped.

## Browser voice transport

The initial regular browser profile registers the native voice transport.
The voice checkpoint acquires microphone capture only after the selected
engine acknowledges its session. Session registration, the control WebSocket
and heartbeat run off the signed helper loop. The browser derives the fixed
media paths from the selected local settings and the server-issued session ID.
It reads the origin-bound engine credential quietly, refuses redirects and
keeps the credential within the network owner.

Releasing a hold before connection closes the pending turn without opening
the microphone. Once capture starts, a release commits through the ordered
control stream. Cancel, transport failure, engine changes and helper loss
revoke the turn and clear buffered output. The transport closes its socket
and attempts deletion of the bound session. The supervisor still launches
under the existing helper checkpoint gate during coexistence.

The `note` checkpoint duty captures a bounded mono WAV after engine and
microphone admission. Signed events carry ordered chunks tied to the
browser-generated recording ID. The browser assembles only the active note
and uploads it as multipart to the bound engine with its thread and retention
setting. The nested helper voice library must include recording ID support.

Live capture derives its half-duplex mode from the selected voice mode. The
transport can gate input, clear buffered audio, mute output, interrupt the
current response or yield playback to Tutor. Realtime interruption drops
queued browser audio and clears helper playback. Normal conversation endings
can rearm the configured detector. Microphone, detector and
session failures keep wake stopped across helper restarts until explicit
rearm or a change to a granted microphone status. The orb reports the cause as an ended state.
Pausing discards pending wake hits and keeps the detector disarmed until
resume. When the local orb settings disallow wake on battery, the supervisor checks the current power
source before arm and releases the wake capture on battery power. The orb
reducer reads the existing leash and follow-up duration settings. A continuous
voice turn closes after the configured quiet period (8 seconds by default).
Server speech and output activity suspend that deadline. PCM and heartbeats
do not extend it. A released Live PTT session closes after 120 seconds
unless the user starts another hold.

The orb panel projects the same pure lifecycle reducer used by Desktop. Its
actions and voice commands are bound to the acquired surface and voice
leases respectively. Drag settlement updates the normalized dock placement
through the browser settings writer. Reset Home removes the placement
fields. Helper theme calls cache one validated snapshot in the helper and
broadcast the theme event to its isolated pages.

An orb checkpoint with desktop duties also starts the signed Notify page. The
page's canonical work and approval summaries feed the orb's work dots and
attention badge. The helper publishes those summaries to the orb presentation
with the same fields the Desktop page already consumes.

### Mac menu-bar actions

Screen menu items use the same authenticated capture duty as the system
chords. Each item's availability follows the current signed HUD lease.
Screenshot and region capture also require a ready local capture helper.
The Ambient Orb submenu reads the signed Orb window's state. A click carries
the state it saw and the helper checks it before acting. Hiding the voice
control preserves Attention and Live work.

Known orb and Notify leases forward Open App and the pending approval count
to the browser UI sequence. A visible Open App action yields activation to
the browser on macOS 14 and later. The browser clears the tray count when
the Notify lease ends and rejects shell actions from a retired lease.

The ordinary browser that owns the host runtime acquires the signed Orb and
hidden Notify publisher. Its Notch lease can read the canonical Attention,
live work and agent summaries using the browser's pinned engine session.
Only the signed Notify page can request those reads. The browser delivers
bounded fragments through the helper channel. The publisher is bound to the
host listener's serving lifetime and the selected engine session. The browser
pauses fragments while checking scope, verifies the publisher before releasing
a complete reply or dispatching a shell action, and retires a revoked lease. The UI commit checks a per-delivery fence for the
owner file and selected engine settings, and the generation of the browser’s
Keychain session writes, without reopening those resources on UI.

The Orb's Needs you drawer opens the selected item in the browser's existing
Attention window. Each gesture carries the rendered correlation and a unique
attempt. Notify drains and reports that attempt from its current document. A
navigation or missing report releases the Orb without replaying the action.
Open commits in the admitted Notify document before dispatch. That attempt
remains consumed across reload and expiration, and browser authority is
checked again before opening the destination. When the result of a committed
Open is missing, the Orb asks the person to check the browser.
Attention owns approval and form submission. Dismiss applies to the
notch display, and the run drawer opens the selected item in Live work.
The signed Orb bounds the drawer height and widens for a hovered run label.

The Orb publishes a completion badge only after its existing scoped, observed run completion has finished the notch presentation. The browser checks the live notch lease and pinned scope again before updating its menu-bar item. A cross-process monotonic presentation-start fence rejects a badge emitted after a menu click for an older visible completion. A short in-flight periodic scope check holds the already pinned signal briefly; a changed scope, newer signal, or retired lease discards it. The badge clears after a successful Runs open, a scope reset, helper teardown, or a menu-bar click; pending approvals keep their existing priority.
