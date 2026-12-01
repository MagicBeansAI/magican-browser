# Magican desktop helper

The Mac browser can launch its embedded `Contents/Helpers/Magican Helper.app`
with `--magican-desktop-helper`. The helper is an accessory application with
the signing identifier `ai.magicbeans.magican.desktop-helper`. The browser
must be signed as `ai.magicbeans.magican` with the same Apple Team and
certificate class. The helper is signed before the outer browser bundle.

The browser launches the installed application through Launch Services. The
IPC path is unique to each launch inside the login user's private temporary
directory. An exclusive lock lets one browser hold the listener at a time.
Each side checks uid, the expected PID in the connection's audit token, and
the live peer's signature before sending or reading messages.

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
the initial delay restored after a stable session. Browser shutdown cancels
the session. The helper currently provides the handshake and heartbeat.
