# Drop/Lite browser shim

The Magican Home and Feed primary documents use the existing document-scoped
Magican Host bridge. Lite starts when the page registers its current scoped
projection. Native input targets the visible, activated tab in the key
browser window, including when several panes are visible in a split.
The typed Drop bar pauses browser autocomplete while it accepts a Drop. The
current card's bounded title, byline and position can appear beside the
native mic. Svelte owns generated surface content and the existing guarded
decision controls.

On macOS and Linux, the admitted Home/Feed document supplies the page snapshot
through Thread binding, feeds typed Drops through the native bar, and projects
the card frame. The Linux renderer adds only the Drop member to the packaged
document's host bridge. The browser still requires the current Home or Feed
path for every Drop command, including after an in-document route change.

The Mac Left Option hold uses native events in the key browser window.
The mic and Option hold use the signed helper's local recording and
transcription facilities. The packaged helper must be enabled for the
checkpoint with `--magican-desktop-helper`. An explicit helper voice duty
already owns the recorder, so a Lite hold remains unavailable during that
checkpoint. Apple native speech synthesis plays the current caption.
Changing the focused card cancels a pending hold, capture and playback. Hold
and release identify the same card and capture so the page can reject a late
event. Listen consumes a gesture for each bounded queue. It stops after the
last item or after five minutes. Leaving the tab, switching mode, or enabling
No AI cancels capture and playback. A missing helper or a
denied permission leaves the typed Drop bar available. The existing engine
session handles intake and request authorization.

On Linux, Listen uses Chromium's native Speech Dispatcher integration. Start
the browser with `--enable-speech-dispatcher` and a working local Speech
Dispatcher installation with a native voice. Without it, Listen reports
unavailable. The active browser window owns the utterance, and window
deactivation, tab detachment and the shared document gates cancel it.
The Linux activation reply sets `listenUsesLocalSpeech` so the attached
Feed can offer Listen independently of engine voice readiness.
The microphone button and Left Option hold remain macOS features.

See the Drop/Lite native bridge contract in the browser work plan for the
page API and event payloads.
