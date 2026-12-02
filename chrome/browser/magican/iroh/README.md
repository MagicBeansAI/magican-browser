# Mac device-pipe helper

The browser launches the packaged `Magican Iroh Helper.app` as a child
without activating an app window. Browser and helper authenticate the
private Unix socket using the peer's audit token, expected process ID,
same effective user, and code-signing identity. The helper's separate
owner lock remains held until its route exits. Only an authenticated
helper receives the reserved loopback descriptor.

The supervisor publishes a live `VerifiedPipeLease` after the helper
validates the listener and dials the pinned server. Edge holds the lease
until the last outgoing request for its generation ends. Invalidating
the lease stops new work. Retaining it while cancelling the old
requests keeps the loopback port reserved. The browser closes the
private channel on stop, profile teardown, or a route switch.

For an explicit iroh selection, pass the authenticated v1 reach member and
the enrollment pin to `TargetForPairedReach`. Refresh addresses for the
same server and peer. A mismatch requires re-pairing, and unavailable
reach must retire the active pipe. Edge's connection owner retains the
selected route during failure. It stops the old supervisor generation
before opening another, and obtains the effective origin only from the
live lease. A serial worker finishes releasing the old helper's owner
lock before the next launch. No route selection or loopback authority is
read from a renderer or a loopback URL in preferences.

## Release inputs

Set `magican_iroh_artifacts_dir` to the architecture's staged directory
from the matching Magician workspace lock. It contains the
`magican-iroh-helper` executable built from the `magician-iroh` crate's
`mac-helper` feature and `iroh-helper-entitlements.plist`. The plist
must grant `keychain-access-groups` containing only
`<TeamID>.ai.magicbeans.magican.iroh-helper` to the helper. Use the
browser's signing team for the nested app. The optional input keeps
unsigned development builds viable. Without the signed accessory the
route reports helper unavailable.

The signed checkpoint covers Keychain creation, denial to differently
signed clients, persistence across the signed update, direct and
relayed connections, and generation cancellation on child exit.
