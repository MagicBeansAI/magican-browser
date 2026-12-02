# G2 · Grok · Inventory of the Tauri desktop app (Phase 2, step 1)

Read first: `$FORK/plans/work/README.md` (rules), `$FORK/plans/designs/how-it-fits.html` Seam 3 (the Tauri duty table) and Phase 2.

## Goal
Phase 2 (retire Tauri duty by duty) cannot be sized until every command and window is listed. how-it-fits counts 182 commands and 11 windows. Produce the complete inventory so the phase can be estimated from facts.

## Read only
Source: `$MAG/desktop/src-tauri/src/` (Rust; `main.rs`, `host_gateway.rs`, `overlay.rs`, `edge_client.rs`, `native_runtime.rs`, voice, orb and the rest), `$MAG/desktop/src/` and `desktop/dist` (OrbSurface, setup pages), and callers in `$MAG/ui/unified-ui/` (search `invoke(` and `__TAURI_INTERNALS__`). You write exactly one file: `$FORK/plans/work/out/G2-tauri-inventory.md`, plus your status file.

## Output format
1. **Commands:** one row per `#[tauri::command]`:
   `command | file:line | what it does (one line) | callers (UI file:line) | macOS permission it needs (Accessibility, Screen Recording, Mic, Speech, Input Monitoring, Full Disk Access, Automation, Camera, none) | state it owns | Seam 3 group (host gateway, overlay, voice, gestures, orb/tray, setup, install, Edge, credentials, other) | proposed home (browser C++, browser helper process, Rust core, delete) | size S/M/L`
2. **Windows:** all 11, with label, config location, level and flags, what it shows, and which commands it calls.
3. **Host gateway routes** (`host_gateway.rs`, ~30): method, path, handler, caller.
4. **Processes Tauri spawns** (speech helper, CuaDriver, osascript and so on), with the spawn site.
5. **Count check:** your command count against 182 and window count against 11; explain any difference.
6. **Unknowns**, each with the file you got stuck in.

## Rules
- Every row cites `path:line`. Open the code; do not infer from names.
- No builds, no edits outside your output file.

## Done when
Counts reconcile (or the difference is explained), and status is `review`. C1 spot-checks 15 rows.
