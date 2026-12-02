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
