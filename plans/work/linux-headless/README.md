# Linux headless Magican Browser: build, stage, run (P5-headless S4)

Design: `plans/work/out/design-C2-p5-headless-shell.md` (approved by C1, 3 Dec 17:55). None of this has been built or run yet; the first run is on the Linux x64 builder (user action U10).

| File | What it is |
|---|---|
| `args.gn` | GN args for `out/LinuxHeadless`: official, headless-only Ozone, no GTK/X11/Wayland, no CUPS/Pulse/Widevine. Targets: `chrome chrome_sandbox`. |
| `stage.sh` | Copies the runtime files of a build into a staging dir that becomes `/opt/magican-browser/` (binary renamed `magican-browser`, helper named `chrome-sandbox`). |
| `policies/managed/magican.json` | Managed policy, staged under `policies/` and installed by the Dockerfile at `/etc/magican-browser/policies/managed/` (the Linux policy path after S3): `RemoteDebuggingAllowed=false`, so remote debugging is off by policy too, not only by the native-automation check in official builds. |
| `make-seccomp-profile.sh` | Derives the container seccomp profile from the Docker engine's own default, adding what Chromium's namespace sandbox and Magician's non-setuid bubblewrap boxes call: `clone` and `unshare` with namespace flags, and `mount`, `umount2` and `pivot_root` (which the kernel allows only inside a user namespace the caller made). `setns` and `clone3` keep their defaults. Refuses an input of unexpected shape. Requires `jq`. |

## First build (on the builder, when builds are allowed)
1. Add `target_os = ["linux"]` to `.gclient`, then `gclient sync` (Linux sysroot and deps).
2. `mkdir -p out/LinuxHeadless && cp plans/work/linux-headless/args.gn out/LinuxHeadless/`
3. `gn gen out/LinuxHeadless --check`. This is the first proof that the headless-only Ozone config links `chrome`, and that `//chrome/browser/magican/automation` compiles on Linux (see `out/linux-compile-read-C2-p5-s1.md`).
4. `autoninja -C out/LinuxHeadless chrome chrome_sandbox`
5. `plans/work/linux-headless/stage.sh out/LinuxHeadless /tmp/magican-browser-stage`
6. Runtime library list for the image: `chrome/installer/linux/debian/calculate_package_deps.py` on the staged binary (not a hand-kept list).
7. Image smoke, in a container started with the derived profile, from an image built with `--build-context magican_browser=<stage>` and `--build-arg MAGICIAN_BWRAP_SETUID=0`, both as the `magician` user:
   - **one jail start must succeed:** `bwrap --unshare-all --die-with-parent --ro-bind / / --proc /proc --dev /dev true` exits 0 (with the `docker run` options in "Sandbox");
   - **one browser start must succeed with its sandbox on:** `/opt/magican-browser/magican-browser --headless --dump-dom about:blank` prints a document and the log has no "No usable sandbox".
   Then start Magician with `MAGICIAN_NATIVE_AUTOMATION=1 MAGICIAN_HEADLESS_BROWSER=1` and confirm the supervisor installs (no WARN) and agent-browser's hello advertises Quiet input.

## Image
Magician's `Dockerfile` takes the staged tree as the named build context `magican_browser`:
`docker build --build-context magican_browser=/tmp/magican-browser-stage ...`. Without it, the stage is empty, `/opt/magican-browser/magican-browser` is absent, and the supervisor reports the browser unavailable (Chrome for Testing stays until S6).

## Host requirements
- **Linux 6.5 or newer** on the host (the container shares its kernel). browser.sock pins each peer with `SO_PEERPIDFD`; without it the browser keeps the socket off. Debian 12's stock 6.1 kernel is too old (bookworm-backports or Ubuntu 24.04's 6.8 work).
- **Yama `kernel.yama.ptrace_scope` >= 1** on the host. With 0 (common on RHEL/Fedora-derived hosts), a same-uid process could take Magician's verified connection, so the browser keeps browser.sock off. A kernel without the Yama LSM has no `ptrace_scope` file and is treated the same way.
- The supervisor passes its control channel, `--magican-control-fd` (one end of a socket pair). A browser started by hand without it keeps browser.sock off on Linux; with it, browser.sock admits only token-bound hellos.

## Sandbox (never `--no-sandbox`)
- **In a container:** the user-namespace sandbox. Run with the profile from `make-seccomp-profile.sh`, and build the image with `--build-arg MAGICIAN_BWRAP_SETUID=0`: Magician's bubblewrap boxes must run **non-setuid, on user namespaces**, because setuid bubblewrap in a container without `CAP_SYS_ADMIN` can't create its mount namespace (Magician's headless gate tests a box at startup and stays off if none starts). The host must allow unprivileged user namespaces (Debian: `kernel.unprivileged_userns_clone=1`; Ubuntu 23.10+: an AppArmor rule permitting `userns` for the container, since `kernel.apparmor_restrict_unprivileged_userns=1` blocks it by default).
  - Two more Docker defaults stop bubblewrap even with that profile: the default AppArmor profile (`docker-default`, on Debian and Ubuntu hosts) has `deny mount,`, and Docker's masked `/proc` (read-only `/proc/sys`, hidden files) makes the kernel refuse a fresh `/proc` mount from an unprivileged user namespace, so `--proc /proc` fails. Run the container with:
    ```
    docker run --security-opt seccomp=magican-seccomp.json \
      --security-opt apparmor=unconfined \
      --security-opt systempaths=unconfined \
      --security-opt no-new-privileges=true ...
    ```
    (or an AppArmor profile of your own that allows `mount`, `umount` and `pivot_root`, instead of `unconfined`). Chromium's own sandbox doesn't need these (it only chroots), but Magician's headless gate tests one bubblewrap box at startup and stays off until one starts.
  - **Accepted exposure, and what keeps it bounded:**
    - The profile's container-wide `clone`/`unshare`/`mount` let any process in the container make user namespaces and mount inside them, so the kernel's user-namespace code is reachable from the container. Keep the host kernel patched.
    - `systempaths=unconfined` unmasks `/proc` and makes `/proc/sys` writable. The kernel checks sysctl writes by uid, not capability, so a **uid-0 process in the container** could write `kernel.core_pattern` (a known escape to host root) or `/proc/sysrq-trigger`. Root inside the bubblewrap or Chromium user namespaces maps to the `magician` uid and can't.
    - So: the image runs as `magician` (`USER magician`); **never run the container, or a `docker exec`, as root**; and `no-new-privileges=true` closes the setuid routes to root (non-setuid bubblewrap and Chromium's user-namespace sandbox both work under it, which is why `MAGICIAN_BWRAP_SETUID=0` matters here). A follow-up could keep `/proc` masked by not giving Docker boxes a fresh `--proc`.
- **On a VM or bare metal (systemd service, no container):** the SUID helper `chrome-sandbox` (root, 4755) works when user namespaces are off. Inside a container without `CAP_SYS_ADMIN` it cannot create its namespaces, so it is not the container answer.
- The sandbox also calls `chroot`, which the default profile allows only with `CAP_SYS_CHROOT`. Docker grants it by default; keep it if you `--cap-drop` others.
- If neither works, Chrome itself refuses to start ("No usable sandbox!"). The supervisor then reports the engine unavailable and the chain stays on CloakBrowser.

## Known residual (C1, 3 Dec 17:55)
`--password-store=basic`: the profile's cookies use OSCrypt's fixed key on Linux. Mitigated by a tenant-owned 0700 data volume and one browser per data root; libsecret or a Magician-supplied key comes with P7-linux.
