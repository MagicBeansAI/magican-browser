# X2 · Codex · Desktop scheme change, then embedding v2 migration

Read first: `$FORK/plans/work/README.md` (rules). Repo: `$MAG`. Others commit to `meetable_bot` while you work; rebase, never push. Follow `$MAG/AGENTS.md` and `$MAG/CLAUDE.md` (its docs-guard hook wants a docs page for runtime changes).

## Worktree
`git -C $MAG worktree add $MAG/../wt-x2-desktop-embed -b wt/x2-desktop-embed meetable_bot`.

## Part 1 · Desktop gives up `magican://` (small, ships with X1 item 5)
- Tauri stops registering `magican` and registers `magican-desktop` instead: `$MAG/desktop/src-tauri/tauri.conf.json:41`, `$MAG/desktop/src-tauri/src/main.rs:577`.
- It keeps handling exactly two routes, now arriving as `magican-desktop://connect?kind=desktop` (Edge enrollment) and `magican-desktop://android-observation[/play-integrity]` (Keychain-backed approval). Path and query are unchanged; only the scheme differs.
- Page deep links (`magican://task/…` and the rest) are no longer Tauri's job. Remove that path only if nothing else calls it; otherwise leave it and say so.
- Check every place that builds or parses `magican://` in `desktop/`, `ui/unified-ui/` and the Rust server (`grep -rn "magican://"`), list them in your status with `path:line`, and change only those that must change.
- `nice -n 19 cargo check -p <tauri crate>` only. No Tauri bundle build.

## Part 2 · Embedding v2 migration (the only server change in scope)
Decision (30 Nov, benchmarked): move local and hosted embeddings from pplx-embed-v1-4b to **pplx-embed-v2-context-0.6b in non-contextual mode, 1024 dims**. Contextual mode tested worse; never use it. Queries use `input_type=query`, documents `input_type=document`. Local and hosted vectors are interchangeable (cosine 0.9975). Hosted path is OpenRouter (requires `input_type`); Perplexity's own API returns int8/binary only, so do not use it. There is no GGUF/ONNX of this model and Ollama cannot serve it, so the local runtime is a Python/MPS sidecar speaking the same OpenAI-style HTTP shape. Benchmark venv and weights: `/Volumes/SSD1/magican-browser/bench-env` (read only).

1. **Plan first** → `$MAG/docs/plans/2026-12-01-embedding-v2-migration.md`. Find today's path: embeddings go to Ollama over HTTP at `127.0.0.1:11435` (`magicllm`, the vector index crate `magician-vector-index`, config in `magician-config.yaml` / `llm-router.yaml`). Cover: a generic OpenAI-style embedding provider in `magicllm` with an `input_type` field; config for local sidecar vs hosted; dimension change 2560→1024 (verify the current dimension in code) and where the index records it; a one-time re-embed job that is resumable and never mixes models in one index; rollback; the sidecar's lifecycle under the supervisor; egress consent for the hosted API. Set status `review`; C1 approves before you write code.
2. **Implement** in that order, one commit per step, with unit tests per crate.

## Do not
- Read `keys.env`, `.env`, the Keychain, or call OpenRouter with real keys. Tests use a local fake server.
- Change any other server behaviour.

## Done when
Part 1 committed and reviewed. Part 2 plan approved, then implemented with crate tests passing and a docs page per the docs-guard hook.
