# Magican OS capabilities

The interfaces describe available operations without requiring a macOS SDK.
The default implementation reports `kUnsupported`. A supported adapter can
report `kMissing` or `kUnknown` for an individual permission. Translate grants
to the caller's existing words at its boundary.

The process holding the grant owns the adapter. The browser's factories and
the helper's authenticated handlers remain the entry points. A quiet
permission or Keychain read does not prompt. The separate GN targets for
permission requests, Keychain authorization and mutation, and URL opening
are visible only to the callers that already admit those operations. Setup
continues to consume its user gesture and the voice helper checks its lease.
The gateway relay allowlist is outside this interface.

Build command descriptions as data. Run them using the caller's existing
runner and cancellation path. Input is limited to listen-only monitoring and
cannot synthesize OS events. The existing Chromium status tray remains with
its own owner.

Browser setup uses the browser's permission status and sends its approved
System Settings URL to AppKit. Setup's own TCC prompts (microphone,
accessibility, screen recording, input monitoring) go through the browser's
permission-request factory; Full Disk Access, Speech Recognition and
Messages Automation keep their caller routes. The app controller retains
enrollment and
attention routing. When it rewrites a link for the desktop compatibility path,
the macOS URL handler forwards the rewritten native URL as-is. Launch failures
are reported without including the URL.

The browser gateway keeps its loopback listener and existing command runners.
The Messages status route checks Full Disk Access without opening the database.
A query uses the browser's grant and opens the fixed local Messages database.
Edge uses the same browser credential factory and host readiness routes.
