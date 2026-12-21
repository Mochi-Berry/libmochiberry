# MochiBerry tier matrix vs Node.js / Bun.js

Host: Windows x64 (MinGW-w64 gcc 15.1). Same workload for every engine:
`benchmarks/bench_workload.js` = `20 x (fib(26) + sumTo(100000))`,
result `BENCH_RESULT 100003427860` (verified identical on all engines).

Versions: node v26.4.0, bun 1.4.5, MochiBerry 0.0.4_alpha (quickjs-ng 0.18.0).

## A. Whole program, process wall-clock (startup included), interleaved

| Engine / mode                         | min ms | median ms | startup ms | net exec ms |
|---------------------------------------|-------:|----------:|-----------:|------------:|
| Node.js (V8 JIT)                      |    222 |       243 |         68 |         ~154 |
| Bun.js (JSC JIT)                      |    146 |       160 |         86 |          ~60 |
| Bun.js AOT (`bun build --compile`)    |    149 |       167 |        103 |          ~46 |
| MochiBerry interp (`mbjs app.js`)     |    765 |       805 |        222 |         ~543 |
| MochiBerry AOT VM (`mbvm app.mbc`)    |    592 |       638 |         67 |         ~525 |
| MochiBerry AOT native (`mbjsc -e`)    |    604 |       629 |         66 |         ~538 |

## B. In-process tiers (same workload, execution only)

| Tier                                   | min ms | median ms | note |
|----------------------------------------|-------:|----------:|------|
| interpreter (`MBJS_Eval`+`MBJS_Call`)  |   1476 |   1529.6  | baseline |
| JIT no-compile (`BACKEND_NONE`)        |   1471 |   1581.3  | never compiles -> interp speed |
| TurboJet native (direct x86-64, Tier 1)|     56.7 |   57.9  | 26x vs interp, no C toolchain |
| CC JIT (`BACKEND_CC`, cold compile)    |   4185 |   5072.3  | includes cc + dlopen each run |

## C. TurboJet detail (bench_turboj)

- Tier 0 compile latency: **69 us/function** (no C compiler involved)
- fib(30): interp 805 ms -> turbo 26.2 ms  (**30.7x**)
- 2000 x fib(20): interp 13.3 s -> turbo 0.41 s  (**32.6x**)
- sum(1..1e6): interp 32.6 ms -> turbo 6.8 ms  (**4.8x**)
- Tier 1 guard: calls=2001 deopts=0 fallbacks=0

## D. CC JIT cold vs warm (persistent disk cache)

- cold (compile + dlopen): ~2377 ms first call
- warm (dlopen cached .so): ~101 ms first call

## Mapping to the requested matrix

| Requested mode                 | This build |
|--------------------------------|------------|
| nodejs JIT                     | Node.js V8 |
| bunjs JIT                      | Bun.js JSC |
| bunjs AOT                      | `bun build --compile` |
| mochiberry jit mbc             | TurboJet native (Tier 0/1) |
| jit no compile                 | JIT `BACKEND_NONE` (interp) |
| jit compile native             | TurboJet (direct) / CC (`BACKEND_CC`) |
| aot vm .mbc                    | `mbjsc -b` -> `mbvm app.mbc` |
| aot native                     | `mbjsc -e` -> C -> gcc |

Build/run notes: CC backend requires the host to export `MBJS_*`
(`-Wl,--export-all-symbols`), otherwise compiled shims resolve 0.

## E. Whole-program TurboJet hook (opt-in, `MBJS_TURBO_WHOLE=1`)

Bytecode functions keep their own source text, so the interpreter can hand a
hot function to TurboJet verbatim. When `MBJS_TURBO_WHOLE=1` is set, eligible
bytecode functions (plain, source retained, int32 args, inside the template
subset) run as native code; anything else falls through to the bytecode path
unchanged. Off by default.

Same workload, best of 5, process wall-clock:

| Engine / mode                          | ms  | vs plain |
|----------------------------------------|----:|---------:|
| Node.js (V8 JIT)                       | 134 |          |
| Bun.js (JSC JIT)                       |  75 |          |
| Bun.js AOT                             |  81 |          |
| MochiBerry interp                      | 563 |          |
| MochiBerry AOT `.mbc` VM (plain)       | 551 |    1.0x  |
| **MochiBerry AOT `.mbc` VM + TurboJet**| **99** | **5.6x** |
| MochiBerry AOT native (plain)          | 535 |    1.0x  |
| **MochiBerry AOT native + TurboJet**   | **122** | **4.4x** |

With the hook, the `.mbc` VM path (99 ms) beats Node.js V8 (134 ms) and is
close to Bun (75 ms). Differential testing (10 programs: ints, floats,
strings, closures, overflow, div-by-zero, bitwise, loops, branches) produced
byte-identical output with the hook on vs off -- 0 differences.

## F. Loop-control expansion (break / continue / do-while)

TurboJet now compiles `break`, `continue`, and `do`/`while`. Before this,
any function using them was rejected and ran on the interpreter; now it runs
native. Workload `bench_loopctl.js` = `2000 x work(10000)` where `work` uses a
`continue` and a `break` inside a `for`:

| mode                       | ms (best of 3) |
|----------------------------|---------------:|
| AOT native (plain interp)  |            371 |
| AOT native + TurboJet      |            209 |

~1.8x on this mixed branch/loop workload; pure integer loops (fib, sum) keep
their earlier 30x/5x gains. Differential tests (14 programs incl. nested
loops, do-while, break-in-if) show 0 output differences with the hook on vs off.

## G. Unified dispatch, honest naming, switch (this round)

**Unified per-function tier selector (priority #1).** The whole-program
TurboJet hook is now **default-on**: the plain interpreter (`mbjs`), the
`.mbc` VM (`mbvm`), and the standalone binary all use the same per-function
tier decision inside `MBJS_CallInternal`. Opt out with `MBJS_TURBO_WHOLE=0`.

- Gate is minimal (plain function, simple params, <=4 args, not ctor/generator);
  TurboJet's own parser rejects closures / `this` / calls to other functions,
  so unsupported bodies fall through to bytecode with no behaviour change.
- Verified: 27 differential programs (ints, floats, strings, closures, `this`,
  constructors, arrays, globals, nested loops, do-while, switch) → 0 diffs
  default-on vs `MBJS_TURBO_WHOLE=0`.
- Default-on timing on the bench workload: ~120–240 ms vs ~590–730 ms with the
  hook disabled (numbers noisy while a sibling engine runs).

**Honest naming (priority #3).** "AOT native" was misleading — the standalone
binary embeds *bytecode* and runs it on interpreter + runtime JIT, it is not
machine-code AOT. Renamed in `scripts/build-native.sh`, `mbvm.c`, README and
docs to "standalone binary (embedded bytecode + runtime JIT)".

**New constructs (priority #4).** TurboJet now also compiles:
- `switch` / `case` / `default` with fall-through and `break` (integer case
  labels; 7 differential cases incl. default-before-case and negative labels)
- `else if` chains (already worked; confirmed)
- `break`/`continue` (previous round)
Still bytecode-only: property/array access with inline caches (Tier 2 work).

**CC vs TurboJet cache (priority #2).** TurboJet is the primary tier for the
whole-program path (it needs no C toolchain and compiles in ~69 us/function).
The CC backend remains only as the general-purpose fallback for the
`mbjs_jit_compile`/`mbjs_jit_call` API when a source is outside TurboJet's
subset but a C compiler is present.
