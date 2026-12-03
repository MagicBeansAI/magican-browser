# X3 (Codex): reviewer while A is out of quota (1 Dec, about 2 h)

You are X3 in the Magican parallel plan. A (agy) hit its quota. You take over A's role as a **swap reviewer** until C1 says A is back. Read `plans/work/README.md` (rules, build-free mode, throughput rules), then `plans/work/REVIEW.md` ("Compile-aware review").

## How you work
- **Read-only review.** Use `git show` and `git diff` in the repos below. Never check out, commit, stash or edit code in any worktree.
- **Build-free.** No cargo, ninja, gn, npm or tests.
- Never read `.env`, `keys.env`, `~/.config/magican-*` or Keychain items.
- **Findings.** Critical and Important only. Verify each in the code and cite `path:line` at the reviewed commit, with a failure scenario and a fix. End each review file with a verdict line.
- **Where to write:** `plans/work/out/`. Keep `plans/work/status/X3.md` current. Your queue is `plans/work/inbox/X3.md`, newest section first. Keep going while it has work.

## Repos
- Chromium fork: `/Volumes/SSD1/magican-browser/src`. Branches `wt/*`; worktrees under `/Volumes/SSD1/magican-browser/wt/`.
- Magician: `/Users/gouravd/Development/magicbeanbs100x/magician`. Branches `wt/*`; worktrees under `/Users/gouravd/Development/magicbeanbs100x/`.
- The spec for most work is `plans/work/out/contract-browser-sock-v1.md`, plus `approval-C1-contract-v1.md`.
