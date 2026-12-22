# MochiBerry Showdown - benchmark report

Host: Windows x64 (MinGW-w64 gcc 15.1). Workloads identik (checksum diverifikasi):

- W1 `int_acc_1m`: `s=(s*31+i)%1000003` 1M iter -> `256782`
- W2 `arr_dense_1m`: isi+jumlah Int32Array 1M -> `121880`
- W3 `call_ret_1m`: 1M panggilan `stepHash` -> `-495707855`
- W4 `fib28`: rekursif fib(28) -> `317811`
- W5 `sumto_10m`: `sumTo(10_000_000)` -> `50000005000000`

## 1. Matrix utama (ms, best-of-N; kecil = cepat)

| Engine / mode | W1 int_acc | W2 arr_dense | W3 call_ret | W4 fib28 | W5 sumTo 10M |
|---|---:|---:|---:|---:|---:|
| Node --max-opt=0 (Ignition) | 29.37 | 68.89 | 54.86 | 40.28 | 270.65 |
| Node --max-opt=1 (Sparkplug) | 16.03 | 48.39 | 34.85 | 15.48 | 175.53 |
| Node --max-opt=2 (Maglev) | 7.77 | 9.35 | 4.55 | 4.28 | 9.97 |
| Node default (TurboFan) | 4.82 | 5.46 | 4.06 | 4.60 | 37.19 |
| Node --jitless (no exec mem) | 23.27 | 68.88 | 56.30 | 42.84 | 228.72 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 14.43 | 48.10 | 55.03 | 41.80 | 92.99 |
| Bun default (JSC JIT) | 4.67 | 5.23 | 1.91 | 3.50 | 9.59 |
| Lumen --tier=interp | 386.00 | 945.00 | 966.00 | 623.00 | 3072.00 |
| Lumen --tier=bytecode | 119.00 | 309.00 | 342.00 | 293.00 | 760.00 |
| Lumen --tier=jit (thr 8) | 7.00 | 26.00 | 18.00 | 54.00 | 14.00 |
| Lumen --tier=jit (thr 0) | 7.00 | 32.00 | 17.00 | 47.00 | 14.00 |
| QuickJS-ng 0.18.0 | 22.80 | 61.04 | 71.08 | 56.57 | 401.44 |
| MochiBerry mbjs --mochilli=off (stack interp) | 25.72 | 66.30 | 89.02 | 58.40 | 371.85 |
| MochiBerry interp + MochiLLI 0a threaded | 31.38 | 60.99 | 82.54 | 58.78 | 338.89 |
| MochiBerry interp + MochiLLI 0b native | 11.27 | 62.58 | 82.80 | 59.05 | 368.38 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 10.76 | 61.08 | 68.33 | 57.91 | 65.71 |
| MochiBerry mbvm AOT .mbc VM | 28.15 | 78.80 | 94.41 | 64.62 | 382.21 |
| MochiBerry standalone native (interp) | 27.83 | 64.06 | 90.39 | 58.73 | 349.83 |
| MochiBerry standalone native + JIT | 10.98 | 63.75 | 64.12 | 58.63 | 57.73 |
| Lua 5.5 stock -O2 | 22.00 | 49.00 | 46.00 | 26.00 | 66.00 |
| Lua 5.5 stock -Os | 19.00 | 52.00 | 56.00 | 27.00 | 55.00 |
| C gcc -O0 | 8.00 | 12.75 | 4.63 | 2.22 | 26.50 |
| C gcc -O1 | 4.56 | 5.88 | 0.91 | 1.84 | <0.001 |
| C gcc -O2 | 5.00 | 6.13 | 0.94 | 0.75 | <0.001 |
| C gcc -O3 | 5.00 | 7.00 | 1.11 | 0.75 | <0.001 |
| C gcc -O3 -march=native | 4.63 | 7.38 | 0.95 | 0.75 | <0.001 |
| mcc native -O0 | 10.50 | 14.25 | 4.31 | 2.81 | 30.00 |
| mcc native -O1 | 11.25 | 13.75 | 4.25 | 2.69 | 27.00 |
| mcc native -O2 | 11.50 | 13.75 | 4.31 | 2.69 | 28.00 |
| mcc native -O3 | 11.25 | 13.50 | 4.69 | 2.56 | 31.50 |
| mcc run (MBC bytecode VM) | 12.00 | 14.50 | 4.06 | 2.88 | 27.50 |

## 2. Geomean W1-W4 vs MochiBerry interpreter (x lebih cepat; >1 = lebih cepat dari mbjs interp)

W5 dipisah dari geomean karena gcc mengoptimasi sumTo jadi closed-form (0 ms).

| Engine / mode | Geomean W1-W4 | W1 | W2 | W3 | W4 | W5 (info) |
|---|---:|---:|---:|---:|---:|---:|
| C gcc -O2 | 25.33x | 5.14 | 10.82 | 94.91 | 77.87 | <0.001 |
| C gcc -O3 -march=native | 24.56x | 5.56 | 8.99 | 93.41 | 77.87 | <0.001 |
| C gcc -O3 | 23.49x | 5.14 | 9.47 | 80.27 | 77.87 | <0.001 |
| C gcc -O1 | 21.09x | 5.64 | 11.28 | 98.26 | 31.67 | <0.001 |
| Bun default (JSC JIT) | 15.27x | 5.51 | 12.67 | 46.66 | 16.71 | 38.78 |
| Node default (TurboFan) | 11.59x | 5.33 | 12.15 | 21.92 | 12.69 | 10.00 |
| C gcc -O0 | 9.59x | 3.22 | 5.20 | 19.25 | 26.32 | 14.03 |
| Node --max-opt=2 (Maglev) | 8.90x | 3.31 | 7.09 | 19.57 | 13.66 | 37.31 |
| mcc native -O1 | 8.42x | 2.29 | 4.82 | 20.95 | 21.73 | 13.77 |
| mcc native -O0 | 8.36x | 2.45 | 4.65 | 20.64 | 20.76 | 12.40 |
| mcc native -O3 | 8.35x | 2.29 | 4.91 | 18.99 | 22.79 | 11.80 |
| mcc native -O2 | 8.34x | 2.24 | 4.82 | 20.64 | 21.73 | 13.28 |
| mcc run (MBC bytecode VM) | 8.13x | 2.14 | 4.57 | 21.91 | 20.31 | 13.52 |
| Lumen --tier=jit (thr 8) | 2.66x | 3.67 | 2.55 | 4.95 | 1.08 | 26.56 |
| Lumen --tier=jit (thr 0) | 2.65x | 3.67 | 2.07 | 5.24 | 1.24 | 26.56 |
| Node --max-opt=1 (Sparkplug) | 2.15x | 1.60 | 1.37 | 2.55 | 3.77 | 2.12 |
| Lua 5.5 stock -O2 | 1.62x | 1.17 | 1.35 | 1.94 | 2.25 | 5.63 |
| Lua 5.5 stock -Os | 1.56x | 1.35 | 1.27 | 1.59 | 2.16 | 6.76 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.54x | 1.78 | 1.38 | 1.62 | 1.40 | 4.00 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 1.36x | 2.39 | 1.09 | 1.30 | 1.01 | 5.66 |
| MochiBerry standalone native + JIT | 1.35x | 2.34 | 1.04 | 1.39 | 1.00 | 6.44 |
| MochiBerry interp + MochiLLI 0b native | 1.27x | 2.28 | 1.06 | 1.08 | 0.99 | 1.01 |
| Node --jitless (no exec mem) | 1.23x | 1.11 | 0.96 | 1.58 | 1.36 | 1.63 |
| Node --max-opt=0 (Ignition) | 1.19x | 0.88 | 0.96 | 1.62 | 1.45 | 1.37 |
| QuickJS-ng 0.18.0 | 1.12x | 1.13 | 1.09 | 1.25 | 1.03 | 0.93 |
| MochiBerry interp + MochiLLI 0a threaded | 0.99x | 0.82 | 1.09 | 1.08 | 0.99 | 1.10 |
| MochiBerry standalone native (interp) | 0.98x | 0.92 | 1.03 | 0.98 | 0.99 | 1.06 |
| MochiBerry mbvm AOT .mbc VM | 0.90x | 0.91 | 0.84 | 0.94 | 0.90 | 0.97 |
| Lumen --tier=bytecode | 0.22x | 0.22 | 0.21 | 0.26 | 0.20 | 0.49 |
| Lumen --tier=interp | 0.08x | 0.07 | 0.07 | 0.09 | 0.09 | 0.12 |

## 3. MochiJIT tier ladder (affine 1M iter; compiler default gcc)

Cold = `.mbcd` kosong; warm = dictionary sudah ada (cache hit tanpa spawn compiler).

| Value | Tier | Nama | Storage | Cold startup | Cold lat.min | Warm startup | Warm lat.min |
|---:|---:|---|---|---:|---:|---:|---:|
| 0 | 0 | MochiLLI(0) | internal | 4.67 ms | 1.087 ms | 4.83 ms | 1.083 ms |
| 2 | 1 | VectorJet(1) | internal | 16.27 ms | 0.135 ms | 19.17 ms | 0.135 ms |
| 3 | 1.5 | LLVM(1.5) | internal | 16.38 ms | 0.139 ms | 16.23 ms | 0.135 ms |
| 4 | 2 | VectorJet(2) | external | 570.28 ms | 0.203 ms | 12.79 ms | 0.203 ms |
| 6 | 3 | VectorJet(3) | external | 460.10 ms | 0.203 ms | 13.14 ms | 0.203 ms |
| 8 | 4 | MochiTurboJ(4) | external | 593.26 ms | 0.203 ms | 12.38 ms | 0.203 ms |
| 10 | 5 | TurboJet(5) | external | 676.83 ms | 0.203 ms | 12.17 ms | 0.203 ms |
| 12 | 6 | MochiTurboJ-PGO(6) | external | 476.05 ms | 0.203 ms | 13.28 ms | 0.203 ms |
| 14 | 7 | LLVM(1.5) | internal | 17.02 ms | 0.135 ms | 16.76 ms | 0.135 ms |

## 4. Tier external dengan compiler cepat `MJ_CC=mcc` (mochicc/TCC core)

| Value | Tier | Cold startup (gcc) | Cold startup (mcc) | Warm startup (mcc) | lat.min (gcc) | lat.min (mcc) |
|---:|---|---:|---:|---:|---:|---:|
| 4 | 2 | 570 ms | 54.7 ms | 1.95 ms | 0.203 ms | 0.338 ms |
| 6 | 3 | 460 ms | 42.8 ms | 1.94 ms | 0.203 ms | 0.338 ms |
| 8 | 4 | 593 ms | 48.6 ms | 2.00 ms | 0.203 ms | 0.338 ms |
| 10 | 5 | 677 ms | 40.9 ms | 2.09 ms | 0.203 ms | 0.340 ms |
| 12 | 6 | 476 ms | 55.6 ms | 3.17 ms | 0.203 ms | 0.338 ms |

## 5. MochiLLI microbench (lli_test: 1M iter `(s*31+i)%1000003`)

- switch reference: **38.360 ms**
- tier 0a threaded: **23.984 ms**
- tier 0b copy-and-patch native: **9.475 ms** (target <10 ms)

## 6. Catatan optimasi

- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` inline di call path.
- TurboJet codegen: immediate fast paths (`x - 1`, `x < 2` tanpa push/pop literal), encoding imm mov ringkas (imm32 zero/sign-extend), safe-range check 5 instruksi (sar 53) menggantikan dua movabs; fib30 ~175 -> ~160 ms, other TJ workloads ikut membaik.
- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).
- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms); warm `.mbcd` startup ~2 ms (mcc) / ~12-13 ms (gcc).
