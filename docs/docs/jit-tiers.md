---
sidebar_position: 8
---

# JIT tiers (MochiJIT and TurboJet)

MBJS stays an interpreter-first engine. On x86-64 hosts it can additionally
compile small functions straight to machine code, with no C compiler and no
temporary files involved.

| Tier | Name | Implementation | Compilation |
| ---- | ---- | -------------- | ----------- |
| 0 | MochiJIT | `mbjs-turboj.c` template emitter | source → parser → x86-64 → executable memory (microseconds) |
| 1 | TurboJet | `mbjs_turbo_invoke` guard | int32 argument checks, deoptimization to the interpreter |
| 2-5 | mochijitty external | `mochijitty` (linked in `mbjs`, `mbjsc`, `mbvm`) | Tier 2 VectorJet(2), 3 VectorJet(3), 4 MochiTurboJ(4), 5 TurboJet(5) — stored in `mochijitty-<arch>.mbcd` |
| fallback | CC backend | `mbjs-jit.c` | source → C shim → `cc -O2` → `dlopen` (milliseconds, needs a toolchain) |

## mochijitty `.mbcd` dictionary (Tier 2-5)

The external JIT tiers owned by mochijitty are persisted in one per-arch
dictionary named `mochijitty-<arch>.mbcd`. Every engine binary (`mbjs`,
`mbjsc`, `mbvm`, and the `cmochi` CLI) auto-detects it at startup: the
current directory is searched first, then the directory of the running
executable. The exact `mochijitty-<arch>.mbcd` name wins; any other nearby
`mochijitty*.mbcd` is accepted when no exact match exists.

- Tier 0 (MochiLLI) stays internal to the interpreter (no `.mbcd` entry) and
  remains switchable with `--mochilli=full|off|auto`, `--no-mochilli`, or
  `MBJS_MOCHILLI`.
- `--mochilli=off` / `--no-mochilli` keeps the pure stack-interpreter
  contract and suppresses the external lookup too.
- `MOCHIJITTY_CACHE=<dir>` searches a specific directory, `MOCHIJITTY_MBCD=<file>`
  selects one file explicitly, `MOCHIJITTY_TIER=2..5` restricts the tier, and
  `MOCHIJITTY_TRACE=1` logs the detected dictionary and tier hits.

`mbjs_jit_new(MBJS_JIT_BACKEND_AUTO, ...)` tries Tier 0/1 first and uses the CC
backend for sources outside the supported subset. Passing
`MBJS_JIT_BACKEND_CC` explicitly forces the runtime-C backend and skips the
direct tier.

## Supported subset

The direct emitter accepts a function expression or declaration with up to
four parameters:

```js
(function (n) {
    var s = 0;
    var i = 0;
    for (i = 1; i <= n; i++) { s += i; }
    return s;
})
```

Supported constructs:

- `var x = <expr>;` and `return <expr>;`
- `if`/`else`, `while`, `do`/`while`, classic `for`, `switch`/`case`/`default`
- `break` and `continue` (targeting the nearest enclosing loop; `break` also
  exits a `switch`)
- `+ - * / %`, comparisons, `&& || ?:`, unary `+ - ! ~`
- bitwise/shift: `& | ^ << >> >>>`
- assignment operators (including `+= -= *= /= %= &= |= ^= <<= >>= >>>=`)
  and `++`/`--` on identifiers
- self recursion through the function name or `arguments.callee(...)`

Bitwise and shift operators use the ECMAScript 32-bit semantics: operands are
converted with ToInt32 (ToUint32 for `>>>`), shift counts are taken modulo 32,
and `>>>` yields an unsigned 32-bit result (which may exceed `INT32_MAX` and
therefore stays exact as a double when boxed). These results are always
bounded, so they never deopt.

Everything else (strings, objects, arrays, property access, calls to other
functions, floating-point literals) is rejected at compile time.
`mbjs_turbo_compile()` then returns `NULL` and the JIT layer keeps the CC
backend or interpreter path.

## Tier 1 guard and deoptimization

Native code runs on 64-bit integers. Before entering it, every argument must
be an int32-tagged MBJS value. A deopt returns to the interpreter with the
original source, so observable JavaScript semantics are preserved:

- non-integer argument (string, object, double, missing argument)
- arithmetic overflow, or a result outside the exact double range
  (`|x| > 2^53`)
- division by zero, `INT64_MIN / -1`, or a non-exact `/`
- unsupported operation encountered while compiling

The interpreter fallback evaluates the source once per context and caches the
function value. Call `mbjs_turbo_cleanup(prog, ctx)` before freeing a context,
and `mbjs_turbo_free(prog)` to release executable memory.

## Using the tier directly

```c
#include "mbjs-turboj.h"

char err[256];
MBJSTurboProgram *p = mbjs_turbo_compile(src, "sum", err, sizeof(err));
if (p != NULL) {
    MBJSJitFn fn = (MBJSJitFn)mbjs_turbo_entry(p);
    MBJSValue r = fn(ctx, MBJS_UNDEFINED, 1, args);
    /* ... */
    mbjs_turbo_cleanup(p, ctx);
    mbjs_turbo_free(p);
}
```

Through `mbjs-jit.h`, the same source goes through
`mbjs_jit_compile()`, `mbjs_jit_call()` or `mbjs_jit_observe()` and the tier is
reported by `mbjs_jit_tier_name()` (`"none"`, `"mochijitty"`, `"turbojet"`,
`"cc"`).

## Benchmarks

Measured with `benchmarks/bench_turboj.c` on Windows x86-64 (MinGW gcc 15.1,
Release). Numbers are host-specific; the interpreter is the same engine build.

| Workload | Interpreter | TurboJet | Speedup |
| -------- | ----------- | -------- | ------- |
| compile `fib` | — | ~60 µs | — |
| `fib(30)` | ~550 ms | ~18 ms | ~30x |
| 2,000 × `fib(20)` | ~8.9 s | ~0.35 s | ~25x |
| `sum(1..1,000,000)` | ~33-41 ms | ~5-10 ms | ~5x |

The tight loop is limited by the exact-double range checks emitted after every
arithmetic operation; recursion benefits most because each native call avoids
interpreter frames and boxing allocations.

## Build and test

```sh
# direct tier tests (no shared library required)
cc -O2 -I. tests/test_turboj.c mbjs-turboj.c -Ldist -lmochiberry -ldl -lm \
   -o build/test-turboj
build/test-turboj

# benchmark
cc -O2 -I. benchmarks/bench_turboj.c mbjs-turboj.c -Ldist -lmochiberry -ldl -lm \
   -o build/bench-turboj
build/bench-turboj
```

With CMake: `cmake --build build --target test-turboj` and `make jittest` (which
runs both `test-jit` and `test-turboj`).
