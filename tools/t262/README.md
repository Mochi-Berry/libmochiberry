# tools/t262 — test262 harness for mbjs

The conformance number we guard engine work with. It replaces the fragile
in-process runner for the cases that mattered: skips that were logged twice,
and a proposal test that crashed the whole run.

```bash
make t262                                    # full suite, build_manual/mbjs.exe
node tools/t262/run.js                       # same thing
node tools/t262/run.js --filter language/expressions/addition
node tools/t262/run.js --features Intl,RegExp --jobs 8 --timeout 5000
node tools/t262/run.js --fail-fast --limit 500
```

`--mbjs P` picks the binary to measure (default `build_manual/mbjs.exe`),
`--suite D` the checkout (default `test262`), `--jobs N` parallelism (default:
CPU count, max 16), `--timeout MS` per test (default 15000).

## What a run means

One result per test file. The variant is chosen from the test's flags:

| flags | variant |
|---|---|
| `onlyStrict` | `"use strict"` prepended |
| `noStrict` | sloppy |
| `raw` | source only — no harness, no strict directive |
| `module` | run with `mbjs -m` |
| none | strict; if it fails it is retried sloppy (test262 says either variant passing is a pass) |

Harness files: `sta.js` and `assert.js` are always included (unless `raw`),
plus every file in the test's `includes:` list, plus `doneprintHandle.js` for
`async` tests. `tools/t262/host262.js` is also injected: it defines the `$262`
host object (`global`, `gc`, `evalScript`, `detachArrayBuffer`); `createRealm`
returns undefined because mbjs has no realm API, so cross-realm tests still fail. Async tests pass when the engine prints
`Test262:AsyncTestComplete`; `Test262:AsyncTestFailure` and timeouts are
failures. Negative tests pass only when the expected error type appears from
the expected phase (`negative.phase`, `negative.type`).

The `mode` field records the variant (`strict`, `sloppy`, `module`, `raw`) for a
passing test. For a failing test it records how it failed instead — `fail`,
`timeout` or `crash` — and `reason` carries the detail (including the sloppy
retry after `| sloppy: ...` when one was attempted).

## Two traps this harness had, and now does not

1. **The strict directive must be the first statement of the file.** Putting
   `"use strict";` after `sta.js`/`assert.js` does not create a directive at
   all, so every "strict" test silently ran sloppy (a first baseline measured
   that way was worthless: strictly-invalid code was accepted).
2. **A thrown error is not a missing `$DONE`.** An async test that throws
   before reaching `$DONE` used to be reported as "never completed"; it now
   reports the actual error, so the reason points at the engine, not the runner.

## Result vocabulary

| result | meaning |
|---|---|
| `pass` | test passed |
| `fail` | test failed (real result — this is the number that matters) |
| `xfail` | failed, but `xfail.txt` says that is expected for now |
| `xpass` | `xfail.txt` says it should fail, but it passed → stale entry |
| `skip` | not run at all, only because `xfail.txt` has a `skip` line with a reason |

Nothing is skipped without a line in `xfail.txt`: a test whose `features:`
are not in `--features` is counted as a **fail**, not dropped.

## xfail.txt

```
xfail <selector> : <reason>
skip  <selector> : <reason>
```

`selector` is `feature:<name>`, `flag:<name>` (e.g. `agent`) or
`path:<glob relative to test262/>`. Every line needs a reason, and a stale
`xfail` shows up as `xpass` rather than silently hiding a fix.

## Isolation and timeouts

Each test is a separate `mbjs` child process with its own generated source file
and a hard timeout (`SIGKILL` on expiry). Only files with test262 frontmatter are
run; `_FIXTURE.js` helpers are not tests. The work file is written next to the
test as a hidden `.<name>.mbjswork.*.js` (so relative `_FIXTURE.js` imports
resolve) and deleted when the child exits. Module tests import their own or each
other's filenames; when a module in the reachable import graph would import a
raw test file, all modules on that cycle get preprocessed copies with the
specifiers rewritten to them (the raw file has no harness includes, so `assert`
would be undefined). A crash — segfault, stack overflow,
abort, spawn failure — is recorded as that test's result (`crashes`/`timeouts`
in the summary) and the run continues. Nothing in a single test can stop the
suite; only `--fail-fast` does that, on purpose.

## Output

* `tools/t262/out/results-<stamp>.jsonl` — one JSON object per test:
  `{file, result, reason, features, mode, duration_ms}`
* `tools/t262/out/summary-<stamp>.json` — counts, top failing features,
  first failures, wall time
* a one-screen summary on stdout

Exit code is 0 only when there are no unexpected failures, so `make t262` can
be used as a regression gate.
