# G1 · Grok · Inventory of the extension's non-CDP duties

Read first: `$FORK/plans/work/README.md` (rules), `$FORK/plans/designs/how-it-fits.html` Seam 2 (the row "Extension duties that aren't CDP").

## Goal
Before the extension can be deleted, every job it does that is not plain CDP needs a home in the browser. how-it-fits names the known ones (overlay and Stop button, live preview via tabCapture and an offscreen side panel, WhatsApp ring watch, ambient browsing feeding page_signals, side-panel HITL prompts, Gmail assist latency hook, notes and Ask context menus). Find all of them, including ones nobody listed.

## Read only
Source: `$MAG/magicutor/extension/` (~12.4k lines JS; start at `manifest.json` and `background.js`). Server side it talks to: `$MAG/magicutor/src/` and callers in `$MAG/magician/`. Chromium tree for the native homes: `$FORK` (grep only). You write exactly one file: `$FORK/plans/work/out/G1-extension-duties.md`, plus your status file.

## Output format
1. **Manifest facts:** every permission, host permission, command, content script and its match pattern, with `manifest.json:line`.
2. **Duty table**, one row per duty:
   `duty | trigger (event, alarm, message, shortcut) | files:lines | Chrome APIs used | server endpoints or messages | data it reads or sends | CDP or not | proposed native home in Chromium (path in $FORK, and why) | size S/M/L | confidence`
3. **Messages:** every message type between background, content scripts, side panel and server, with sender and receiver.
4. **Unlisted duties:** anything not in how-it-fits' list, flagged.
5. **Things you could not determine**, each with the file you got stuck in.

## Rules
- Every row cites `path:line`. Do not guess what code does; open it. Mark a row "unverified" if you only saw a name.
- Native homes must name a real Chromium path you grepped (for example `chrome/browser/ui/views/side_panel/`, `chrome/browser/renderer_context_menu/`). If unsure, write "needs C2".
- No builds, no edits outside your output file.

## Done when
Every file in `magicutor/extension/` (except `*.test.cjs`) is accounted for in at least one row or listed as dead code, and status is `review`. C2 spot-checks 15 rows.
