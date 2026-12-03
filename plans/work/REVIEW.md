# Deep review protocol

The goal is to find **Critical** and **Important** bugs in another agent's commits before C1 builds or merges them. Ignore style, naming and nits.

## Severity
- **Critical:** a security hole (privilege or scope escape, secret exposure, an untrusted page or process gaining agent powers), data loss or corruption, a crash or hang on a normal path, or a build break.
- **Important:** wrong behaviour on a realistic path, a missing error handling path that causes silent failure, a broken contract with the spec or brief, a race, a resource leak, or a test that passes without testing the behaviour.

## Method
1. Read the brief and spec the author worked from, then `git show` each commit in full.
2. For each candidate bug, trace the real code path: callers, inputs, and the state it runs in. Prove it can happen. If you can't build a concrete failure scenario, drop it.
3. Check what the diff touches but doesn't show: callers of changed functions, other users of changed constants, and both ends of every protocol.
4. You may run unit tests for one crate or package at low priority (`nice -n 19`). Run no builds.

## Output
Write to `$FORK/plans/work/out/review-<you>-<target>.md`. For each finding:

```
### [Critical|Important] <one-line defect>
- Where: path:line (commit hash)
- Failure: concrete input or state → wrong result
- Evidence: the code path you traced, with path:line for each step
- Fix direction: one or two sentences (do not edit the code)
- Confidence: high | medium
```

End with "Checked and fine": the risky areas you examined and found correct. Do **not** fix anything. Authors fix after C1 triages the findings. When done, set your status to `review-done`.

## Bug hunts in existing code
The same severities, method and output format apply, with these differences:
- **Target:** the code as it is on `meetable_bot` HEAD in the main magician checkout (`$MAG`). It is read-only; never edit it.
- **Reachability first:** for each finding, show how production reaches it (an entry point, a route, a link, a message), not just that the code is wrong. Skip test-only code.
- **Before filing, check for an existing guard:** a check further up the call chain, a config default, or a test that pins the behaviour.
- **Output:** `$FORK/plans/work/out/hunt-<you>-<area>.md`, ending with "Checked and fine".
- **Timebox:** about 60–90 minutes per area. Depth over breadth: trace fewer paths completely.

## Quality rounds (user rule, 1 Dec; applies to every task from now on)
No work goes to C1's build queue or a merge until both stages are done.

**Stage 1 · self rounds (at least 2).** When you finish a task, bug-hunt your own commits with this protocol. Fix every Critical and Important bug you find, one commit per fix with a test where possible, then run another round. Stop only after at least two rounds, and only when the latest round finds nothing new at those severities. Write each round to `out/self-<you>-<task>-r<N>.md` (findings plus what you fixed).

**Stage 2 · swap rounds (at least 2).** Set your status to `self-done` and C1 assigns a different agent (a different model, at least as strong). The swap agent reviews and bug-hunts the work, and fixes Critical and Important bugs where it can, committing on the author's branch only while the author's status is not `working` on that branch; otherwise it writes the findings for the author. It runs at least two rounds the same way. Output goes to `out/swap-<reviewer>-<author>-<task>-r<N>.md`.

Track progress in your status file: `ROUNDS: self 2/2 · swap 1/2 by <ID>`.

## Compile-aware review (build-light mode, user decision 1 Dec)
Nobody compiles between checkpoints. Every self and swap round therefore also checks that the code **will compile and pass CI**, treating any failure as Critical (a build break):
- **Rust:** every caller of a changed signature, struct field or enum variant updated, including tests and other crates (`rg` the name across the workspace and `desktop/src-tauri`); `use` lists complete, with nothing unused (`#![deny(warnings)]` crates); no duplicate items (two `mod tests`, the same fn twice); match arms exhaustive after adding a variant; `cfg`/feature-gated code is correct for every cfg combination you touched; no `.into()` or `collect()` whose target type is ambiguous; `async` Send bounds across `.await` (no `MutexGuard`/`Rc` held); lifetimes and borrows on new code paths.
- **C++ (Chromium):** `-Werror` is on, so check unused variables, functions and parameters; unreachable code (a `BUILDFLAG` inside a runtime `if` is a constant); shadowing; missing `#include` and `BUILD.gn` `deps` for new headers; `nogncheck`; Objective-C++ nullability; every override marked `override`.
- **TS/Svelte:** types of changed props and events at every call site; imports.
- **Tests:** new tests sit in the right module, are compiled by the target that will run them, and are named so a filter finds them.
Say in each round's file which of these you checked. C1's checkpoint compile errors go back to the author as Critical findings.
