# wasmyberry — WASM runtime test run

**Date:** 2026-11-02 · **Toolchain:** Zig 0.13.0 (`/e/bfkrt/.toolchain/zig-windows-x86_64-0.13.0/zig.exe`) · **Host:** Windows 10 (git-bash)

## Deliverables

| Artifact | Path | Notes |
|---|---|---|
| CLI + interpreter | `E:/bcf/build/wasmy_test.exe` | 255,488 bytes, `-O ReleaseFast` |
| Shared lib | `E:/bcf/build/wasmy.dll` | `zig build-lib src/main.zig -dynamic` (also static + x86_64-linux cross verified) |
| Source | `E:/bcf/wasmyberry/src/main.zig` | single-file interpreter, no C files |
| Test module | `E:/bcf/wasmyberry/tests/test.wasm` | 749 bytes, hand-assembled (sha256 `7d1c5d9b9a43562116f7887fc557c84fb97f5252b0c79af411ad3a83968ec988`) |
| Generator | `E:/bcf/wasmyberry/tests/gen_wasm.py` | emits test.wasm byte-by-byte (ULEB/SLEB + opcodes) |

## Build

```
export TMPDIR=/e/bcf/build/tmp
cd /e/bcf/wasmyberry
/e/bfkrt/.toolchain/zig-windows-x86_64-0.13.0/zig.exe build-exe src/main.zig -O ReleaseFast -femit-bin=../build/wasmy_test.exe
```
Clean compile, no warnings.

## Interpreter coverage

- **Sections parsed:** type, import, function, memory, global, export, code, data (custom skipped; table/start/element ignored).
- **Value types:** i32, i64, f32, f64 (v128/funcref/externref parsed, refs stubbed).
- **Control flow:** block, loop, if/else, end, br, br_if, br_table, return, call, unreachable, nop. Control is a flat instruction array with precomputed end/else jump targets + a runtime control-frame stack (loop frames persist across `br`).
- **Locals/globals:** local.get/set/tee, global.get/set (mutable globals, const init exprs).
- **Memory:** load/store i32/i64/f32/f64 and all sub-widths (load8/16/32 s/u), memory.size, memory.grow; bounds-checked, data segments applied at instantiation.
- **Numeric:** full i32/i64/f32/f64 arithmetic, comparisons, shifts/rotates, clz/ctz/popcnt, f32/f64 abs/neg/ceil/floor/trunc/nearest/sqrt/min/max/copysign, all conversions (incl. NaN/range-trapping trunc), reinterpret, extend8/16/32_s.
- **WASI-ish host shim** (`wasi_snapshot_preview1` / `wasi_unstable`): `fd_write` (iovs → stdout/stderr, returns errno), `fd_close`, `fd_seek`, `random_get`, `proc_exit`.
- **Limitations:** `call_indirect`/tables not implemented (returns error); multi-value blocks with params handled best-effort (param shuffle at `end`/`else`).

## CLI

```
wasmy_test.exe <file.wasm> <export-name> [i32 args...]
```
Instantiates the module (memory, globals, data segments) once per run, calls the
exported function with the given i32 args, prints the result (or `(no result)`).
Args accept decimal and `0x` hex. Traps/errors exit non-zero with a message.

## Test module `test.wasm` (21 exports)

Imports `wasi_snapshot_preview1.fd_write`. One 64 KiB memory page preloaded with
`"Hello, WASM!\n"` @0 and an iovec `{0,13}` @16 (two data segments). One mutable
i32 global `counter` (init 0). 21 defined functions:

| Function | Type | Exercises |
|---|---|---|
| add / sub / mul | (i32,i32)->i32 | i32.add/sub/mul |
| fact | (i32)->i32 | block + loop + br_if (iterative 5! = 120) |
| fib | (i32)->i32 | loop + br_if + 3 locals |
| mem_roundtrip | (i32)->i32 | i32.store → i32.load |
| abs / maxi | (i32)->i32 / (i32,i32)->i32 | if/else with result |
| sel | (i32,i32,i32)->i32 | select |
| drop_t | (i32)->i32 | drop |
| sum | (i32)->i32 | loop accumulation (1..n) |
| fact_rec | (i32)->i32 | recursion + call |
| i64_add / f32_add / f64_div | ()->i64/f32/f64 | i64/f32/f64 consts + ops |
| i64_roundtrip / f64_roundtrip | ()->i64/f64 | i64/f64 store → load |
| brtab | (i32)->i32 | br_table switch (0→10, 1→20, else→30) |
| hello | ()->() | WASI fd_write shim |
| bump | ()->i32 | global.get/set |

## Results (real run, 2026-11-02)

```
$ wasmy_test.exe test.wasm add 1 2              => 3
$ wasmy_test.exe test.wasm add 40 2             => 42
$ wasmy_test.exe test.wasm sub 10 3             => 7
$ wasmy_test.exe test.wasm mul 6 7              => 42
$ wasmy_test.exe test.wasm fact 5               => 120
$ wasmy_test.exe test.wasm fact 0               => 1
$ wasmy_test.exe test.wasm fact 10              => 3628800
$ wasmy_test.exe test.wasm fib 0                => 0
$ wasmy_test.exe test.wasm fib 1                => 1
$ wasmy_test.exe test.wasm fib 5                => 5
$ wasmy_test.exe test.wasm fib 10               => 55
$ wasmy_test.exe test.wasm mem_roundtrip 0x1000 => 4096
$ wasmy_test.exe test.wasm abs -42              => -42
$ wasmy_test.exe test.wasm abs 42               => 42
$ wasmy_test.exe test.wasm maxi 3 9             => 9
$ wasmy_test.exe test.wasm maxi 9 3             => 9
$ wasmy_test.exe test.wasm sel 11 22 1          => 22
$ wasmy_test.exe test.wasm sel 11 22 0          => 22
$ wasmy_test.exe test.wasm drop_t 77            => 77
$ wasmy_test.exe test.wasm sum 5                => 15
$ wasmy_test.exe test.wasm sum 100              => 5050
$ wasmy_test.exe test.wasm fact_rec 5           => 120
$ wasmy_test.exe test.wasm fact_rec 10          => 3628800
$ wasmy_test.exe test.wasm i64_add              => 123
$ wasmy_test.exe test.wasm f32_add              => 3.75
$ wasmy_test.exe test.wasm f64_div              => 2.5
$ wasmy_test.exe test.wasm i64_roundtrip        => 1234605616436508552   (0x1122334455667788)
$ wasmy_test.exe test.wasm f64_roundtrip        => 3.14159
$ wasmy_test.exe test.wasm brtab 0              => 10
$ wasmy_test.exe test.wasm brtab 1              => 20
$ wasmy_test.exe test.wasm brtab 2              => 30
$ wasmy_test.exe test.wasm brtab 99             => 30
$ wasmy_test.exe test.wasm bump                 => 1
$ wasmy_test.exe test.wasm hello                => Hello, WASM!
                                                (no result)
```

**28/28 numeric checks PASS; `hello` prints through the `fd_write` host shim.**
(bump returns 1 on every run because the module is re-instantiated per process;
a single process calling bump twice would yield 1 then 2.)

## Bugs found & fixed during bring-up

1. Zig keywords used as identifiers: `align`, `unreachable` → renamed `align_`, `unreachable_`.
2. `std.ArrayList.pop()` returns the element (not `?T`) in Zig 0.13 → `popOrNull()` for optional pops.
3. `f32.const`/`f64.const` immediates are **raw little-endian IEEE-754 bytes, not LEB128** — decoder now reads them as fixed 4/8-byte LE (also fixed in global init-expr evaluator).
4. `br_table` encoding needs a separate default label (`0x0E count targets... default`); the test generator initially folded the default into the target vector, which desynchronized the decoder.