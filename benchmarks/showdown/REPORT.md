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
| Node --max-opt=0 (Ignition) | 23.73 | 58.70 | 49.09 | 39.53 | 256.07 |
| Node --max-opt=1 (Sparkplug) | 14.48 | 42.37 | 30.73 | 15.86 | 145.11 |
| Node --max-opt=2 (Maglev) | 8.49 | 9.82 | 4.59 | 4.39 | 10.40 |
| Node default (TurboFan) | 4.68 | 5.62 | 4.16 | 4.72 | 37.23 |
| Node --jitless (no exec mem) | 24.70 | 64.60 | 52.38 | 41.22 | 235.72 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 14.26 | 45.09 | 53.92 | 32.59 | 84.17 |
| Bun default (JSC JIT) | 4.78 | 5.16 | 1.64 | 3.21 | 9.82 |
| Lumen --tier=interp | 363.00 | 824.00 | 989.00 | 603.00 | 2851.00 |
| Lumen --tier=bytecode | 107.00 | 278.00 | 294.00 | 251.00 | 668.00 |
| Lumen --tier=jit (thr 8) | 7.00 | 27.00 | 16.00 | 43.00 | 13.00 |
| Lumen --tier=jit (thr 0) | 7.00 | 27.00 | 16.00 | 43.00 | 13.00 |
| QuickJS-ng 0.18.0 | 21.45 | 59.65 | 68.57 | 50.89 | 366.62 |
| MochiBerry mbjs --mochilli=off (stack interp) | 26.66 | 62.72 | 79.12 | 70.94 | 370.96 |
| MochiBerry interp + MochiLLI 0a threaded | 26.27 | 48.81 | 84.70 | 57.48 | 349.01 |
| MochiBerry interp + MochiLLI 0b native | 4.95 | 48.29 | 80.54 | 53.30 | 313.58 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 4.93 | 47.81 | 6.04 | 2.92 | 22.93 |
| MochiBerry mbvm AOT .mbc VM | 24.45 | 65.19 | 78.54 | 58.60 | 322.07 |
| MochiBerry standalone native (interp) | 23.95 | 47.59 | 75.74 | 61.79 | 325.48 |
| MochiBerry standalone native + JIT | 5.18 | 49.04 | 6.05 | 2.90 | 22.27 |
| Lua 5.5 stock -O2 | 20.00 | 41.00 | 41.00 | 23.00 | 54.00 |
| Lua 5.5 stock -Os | 19.00 | 46.00 | 48.00 | 28.00 | 47.00 |
| C gcc -O0 | 7.13 | 13.00 | 3.63 | 1.91 | 27.50 |
| C gcc -O1 | 4.31 | 5.25 | 0.92 | 1.75 | <0.001 |
| C gcc -O2 | 4.13 | 5.63 | 0.97 | 0.69 | <0.001 |
| C gcc -O3 | 4.75 | 5.88 | 1.38 | 0.69 | <0.001 |
| C gcc -O3 -march=native | 4.56 | 5.88 | 0.88 | 0.70 | <0.001 |
| mcc native -O0 | 10.00 | 14.00 | 3.94 | 2.50 | 27.00 |
| mcc native -O1 | 10.75 | 13.25 | 3.69 | 2.38 | 26.50 |
| mcc native -O2 | 10.00 | 13.25 | 4.75 | 2.97 | 28.50 |
| mcc native -O3 | 10.00 | 14.75 | 3.94 | 2.31 | 25.00 |
| mcc run (MBC bytecode VM) | 10.00 | 12.25 | 5.63 | 2.41 | 25.00 |

## 2. Geomean W1-W4 vs MochiBerry interpreter (x lebih cepat; >1 = lebih cepat dari mbjs interp)

W5 dipisah dari geomean karena gcc mengoptimasi sumTo jadi closed-form (0 ms).

| Engine / mode | Geomean W1-W4 | W1 | W2 | W3 | W4 | W5 (info) |
|---|---:|---:|---:|---:|---:|---:|
| C gcc -O2 | 27.91x | 6.46 | 11.15 | 81.65 | 103.11 | <0.001 |
| C gcc -O3 -march=native | 27.47x | 5.84 | 10.68 | 90.42 | 100.91 | <0.001 |
| C gcc -O3 | 24.42x | 5.61 | 10.68 | 57.54 | 103.11 | <0.001 |
| C gcc -O1 | 22.51x | 6.18 | 11.95 | 85.81 | 40.54 | <0.001 |
| Bun default (JSC JIT) | 16.39x | 5.58 | 12.15 | 48.12 | 22.11 | 37.78 |
| Node default (TurboFan) | 11.61x | 5.70 | 11.15 | 19.02 | 15.03 | 9.96 |
| C gcc -O0 | 11.00x | 3.74 | 4.82 | 21.83 | 37.22 | 13.49 |
| mcc native -O1 | 9.31x | 2.48 | 4.73 | 21.45 | 29.87 | 14.00 |
| mcc native -O3 | 9.14x | 2.67 | 4.25 | 20.09 | 30.67 | 14.84 |
| mcc native -O0 | 9.08x | 2.67 | 4.48 | 20.09 | 28.38 | 13.74 |
| mcc run (MBC bytecode VM) | 8.67x | 2.67 | 5.12 | 14.07 | 29.49 | 14.84 |
| Node --max-opt=2 (Maglev) | 8.65x | 3.14 | 6.39 | 17.23 | 16.17 | 35.65 |
| mcc native -O2 | 8.42x | 2.67 | 4.73 | 16.66 | 23.89 | 13.02 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 6.89x | 5.41 | 1.31 | 13.10 | 24.29 | 16.18 |
| MochiBerry standalone native + JIT | 6.77x | 5.14 | 1.28 | 13.07 | 24.48 | 16.66 |
| Lumen --tier=jit (thr 8) | 2.91x | 3.81 | 2.32 | 4.94 | 1.65 | 28.54 |
| Lumen --tier=jit (thr 0) | 2.91x | 3.81 | 2.32 | 4.94 | 1.65 | 28.54 |
| Node --max-opt=1 (Sparkplug) | 2.37x | 1.84 | 1.48 | 2.58 | 4.47 | 2.56 |
| Lua 5.5 stock -O2 | 1.87x | 1.33 | 1.53 | 1.93 | 3.08 | 6.87 |
| MochiBerry interp + MochiLLI 0b native | 1.74x | 5.39 | 1.30 | 0.98 | 1.33 | 1.18 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.70x | 1.87 | 1.39 | 1.47 | 2.18 | 4.41 |
| Lua 5.5 stock -Os | 1.68x | 1.40 | 1.36 | 1.65 | 2.53 | 7.89 |
| Node --max-opt=0 (Ignition) | 1.37x | 1.12 | 1.07 | 1.61 | 1.79 | 1.45 |
| Node --jitless (no exec mem) | 1.28x | 1.08 | 0.97 | 1.51 | 1.72 | 1.57 |
| QuickJS-ng 0.18.0 | 1.20x | 1.24 | 1.05 | 1.15 | 1.39 | 1.01 |
| MochiBerry standalone native (interp) | 1.15x | 1.11 | 1.32 | 1.04 | 1.15 | 1.14 |
| MochiBerry interp + MochiLLI 0a threaded | 1.11x | 1.02 | 1.28 | 0.93 | 1.23 | 1.06 |
| MochiBerry mbvm AOT .mbc VM | 1.06x | 1.09 | 0.96 | 1.01 | 1.21 | 1.15 |
| Lumen --tier=bytecode | 0.26x | 0.25 | 0.23 | 0.27 | 0.28 | 0.56 |
| Lumen --tier=interp | 0.09x | 0.07 | 0.08 | 0.08 | 0.12 | 0.13 |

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

- switch reference: **33.243 ms**
- tier 0a threaded: **22.724 ms**
- tier 0b copy-and-patch native: **9.463 ms** (target <10 ms)

## 6. Catatan optimasi

- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` inline di call path.
- TurboJet codegen: immediate fast paths (`x - 1`, `x < 2` tanpa push/pop literal), encoding imm mov ringkas (imm32 zero/sign-extend), safe-range check 5 instruksi (sar 53) menggantikan dua movabs; fib30 ~175 -> ~160 ms, other TJ workloads ikut membaik.
- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).
- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms); warm `.mbcd` startup ~2 ms (mcc) / ~12-13 ms (gcc).
