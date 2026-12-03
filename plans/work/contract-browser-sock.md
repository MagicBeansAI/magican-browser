# Contract: `browser.sock` (DRAFT v0, owner C1; C2 confirms against the prototype)

How the Rust core reaches the Magican browser's restricted automation client. Decided direction: one owner-only unix socket, two hops per action (how-it-fits, Seam 2; architecture memory). Z builds clients and a mock against this; C2 builds the browser side. Changes go through C1 and bump the version.

## Endpoint
- Path: `<data_root>/run/browser.sock`. The directory is `0700`, the socket `0600`, owned by the user running the browser.
- The browser creates it at startup. If the path exists and nothing accepts on it, the browser unlinks it and binds again.
- Clients find the path from the magician data root they already know. No TCP fallback, no port.
- The browser checks the peer with `getpeereid`; a different uid is closed without a reply.

## Framing
- JSON CDP messages, each followed by one NUL byte (`\0`). This is exactly the JSON mode of Chromium's `--remote-debugging-pipe` (`S/content/browser/devtools/devtools_pipe_handler.cc:296`), so the browser side reuses that reader and writer. No CBOR in v0.
- Messages are UTF-8 JSON objects in standard CDP shape: requests `{id, method, params?, sessionId?}`, responses `{id, result}` or `{id, error:{code,message}}`, events `{method, params, sessionId?}`.
- Maximum message size: 16 MiB inbound (client → browser), per C2 §4.4. Oversize inbound closes the connection. Outbound responses up to 64 MiB; a larger response is replaced with error -32003 "response too large".

## Handshake
The first client message must be:
```json
{"id":0,"method":"Magican.hello","params":{"protocol":0,"client":"agent-browser","lane":null}}
```
- `client`: `agent-browser` or `magicvault`. `lane`: a lane id string or `null`.
- Reply: `{"id":0,"result":{"protocol":0,"browser":"<product/version>"}}`.
- Anything before a successful hello gets `{"id":<id>,"error":{"code":-32001,"message":"hello required"}}` and the connection closes.

## Scope and policy
- Each connection is one restricted client (`IsTrusted=false`). The method allowlist, target filtering, ownership tiers and `Target.*` emulation come from C2's policy spec, ported from `magicutor/src/server/cdp_proxy.rs`.
- Denied methods return `{"code":-32601,"message":"method not allowed: <method>"}`. Clients must surface this, never retry it.
- Several connections may be open at once (one agent-browser per lane, plus MagicVault).
- Closing the socket detaches every session that connection opened.

## Test fixtures
`fixtures/` (Z creates it in its worktree) holds recorded request/response pairs per scenario: hello, `Target.getTargets`, attach plus `Runtime.evaluate`, a denied method, an oversize message, a wrong first message. The mock server replays them; C2's prototype must pass the same set.

## Open (C2 to settle)
1. Whether `Target.*` emulation needs a browser-side session per lane or per connection.
2. Whether input gating needs an extra `Magican.*` method or stays inside the policy.
3. The real size limit.
