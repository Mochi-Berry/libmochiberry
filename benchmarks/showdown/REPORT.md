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
| Node --max-opt=0 (Ignition) | 23.26 | 58.43 | 49.10 | 35.21 | 214.37 |
| Node --max-opt=1 (Sparkplug) | 14.44 | 41.81 | 30.07 | 15.60 | 140.49 |
| Node --max-opt=2 (Maglev) | 7.68 | 8.47 | 4.52 | 4.00 | 9.52 |
| Node default (TurboFan) | 4.77 | 5.32 | 4.10 | 4.56 | 34.72 |
| Node --jitless (no exec mem) | 23.76 | 61.37 | 49.21 | 36.40 | 197.14 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 13.79 | 40.96 | 50.22 | 32.68 | 80.88 |
| Bun default (JSC JIT) | 4.62 | 4.85 | 1.66 | 2.64 | 9.72 |
| Lumen --tier=interp | 345.00 | 786.00 | 904.00 | 579.00 | 2858.00 |
| Lumen --tier=bytecode | 106.00 | 288.00 | 298.00 | 252.00 | 668.00 |
| Lumen --tier=jit (thr 8) | 7.00 | 27.00 | 16.00 | 45.00 | 14.00 |
| Lumen --tier=jit (thr 0) | 6.00 | 27.00 | 16.00 | 44.00 | 14.00 |
| QuickJS-ng 0.18.0 | 21.42 | 53.06 | 62.89 | 45.76 | 336.13 |
| MochiBerry mbjs --mochilli=off (stack interp) | 24.62 | 58.77 | 75.90 | 54.01 | 328.73 |
| MochiBerry interp + MochiLLI 0a threaded | 27.68 | 57.49 | 73.63 | 52.34 | 308.48 |
| MochiBerry interp + MochiLLI 0b native | 10.67 | 55.08 | 75.42 | 51.88 | 306.82 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 10.82 | 55.42 | 9.38 | 3.65 | 22.89 |
| MochiBerry mbvm AOT .mbc VM | 25.30 | 63.53 | 80.75 | 57.30 | 315.69 |
| MochiBerry standalone native (interp) | 24.44 | 55.08 | 75.45 | 53.65 | 307.78 |
| MochiBerry standalone native + JIT | 10.66 | 55.13 | 9.69 | 2.93 | 22.32 |
| Lua 5.5 stock -O2 | 19.00 | 41.00 | 44.00 | 23.00 | 51.00 |
| Lua 5.5 stock -Os | 19.00 | 44.00 | 47.00 | 27.00 | 49.00 |
| C gcc -O0 | 7.00 | 10.50 | 3.63 | 1.94 | 25.00 |
| C gcc -O1 | 4.25 | 5.00 | 0.86 | 1.84 | <0.001 |
| C gcc -O2 | 4.25 | 5.13 | 0.84 | 0.67 | <0.001 |
| C gcc -O3 | 4.38 | 5.13 | 0.86 | 0.67 | <0.001 |
| C gcc -O3 -march=native | 4.31 | 5.00 | 0.84 | 0.66 | <0.001 |
| mcc native -O0 | 9.75 | 12.25 | 3.63 | 2.38 | 25.50 |
| mcc native -O1 | 9.75 | 12.50 | 4.00 | 2.50 | 29.00 |
| mcc native -O2 | 10.00 | 13.50 | 3.81 | 2.44 | 25.50 |
| mcc native -O3 | 10.00 | 12.75 | 3.69 | 2.47 | 26.00 |
| mcc run (MBC bytecode VM) | 10.38 | 13.00 | 3.75 | 2.53 | 26.00 |

## 2. Geomean W1-W4 vs MochiBerry interpreter (x lebih cepat; >1 = lebih cepat dari mbjs interp)

W5 dipisah dari geomean karena gcc mengoptimasi sumTo jadi closed-form (0 ms).

| Engine / mode | Geomean W1-W4 | W1 | W2 | W3 | W4 | W5 (info) |
|---|---:|---:|---:|---:|---:|---:|
| C gcc -O3 -march=native | 26.55x | 5.71 | 11.75 | 89.93 | 82.33 | <0.001 |
| C gcc -O2 | 26.32x | 5.79 | 11.47 | 89.93 | 80.37 | <0.001 |
| C gcc -O3 | 26.02x | 5.63 | 11.47 | 88.36 | 80.37 | <0.001 |
| C gcc -O1 | 20.49x | 5.79 | 11.75 | 88.36 | 29.29 | <0.001 |
| Bun default (JSC JIT) | 15.68x | 5.33 | 12.13 | 45.83 | 20.44 | 33.82 |
| Node default (TurboFan) | 10.58x | 5.16 | 11.05 | 18.52 | 11.84 | 9.47 |
| C gcc -O0 | 10.35x | 3.52 | 5.60 | 20.94 | 27.87 | 13.15 |
| mcc native -O0 | 8.71x | 2.52 | 4.80 | 20.94 | 22.74 | 12.89 |
| mcc native -O3 | 8.45x | 2.46 | 4.61 | 20.58 | 21.88 | 12.64 |
| Node --max-opt=2 (Maglev) | 8.43x | 3.20 | 6.93 | 16.80 | 13.50 | 34.53 |
| mcc native -O1 | 8.35x | 2.52 | 4.70 | 18.97 | 21.60 | 11.34 |
| mcc native -O2 | 8.29x | 2.46 | 4.35 | 19.91 | 22.15 | 12.89 |
| mcc run (MBC bytecode VM) | 8.25x | 2.37 | 4.52 | 20.24 | 21.34 | 12.64 |
| MochiBerry standalone native + JIT | 4.34x | 2.31 | 1.07 | 7.83 | 18.44 | 14.73 |
| MochiBerry default auto (MochiLLI -> TurboJet) | 4.12x | 2.28 | 1.06 | 8.09 | 14.82 | 14.36 |
| Lumen --tier=jit (thr 0) | 2.69x | 4.10 | 2.18 | 4.74 | 1.23 | 23.48 |
| Lumen --tier=jit (thr 8) | 2.57x | 3.52 | 2.18 | 4.74 | 1.20 | 23.48 |
| Node --max-opt=1 (Sparkplug) | 2.14x | 1.70 | 1.41 | 2.52 | 3.46 | 2.34 |
| Lua 5.5 stock -O2 | 1.66x | 1.30 | 1.43 | 1.72 | 2.35 | 6.45 |
| Bun BUN_JSC_useJIT=0 (LLInt) | 1.59x | 1.78 | 1.43 | 1.51 | 1.65 | 4.06 |
| Lua 5.5 stock -Os | 1.54x | 1.30 | 1.34 | 1.61 | 2.00 | 6.71 |
| MochiBerry interp + MochiLLI 0b native | 1.27x | 2.31 | 1.07 | 1.01 | 1.04 | 1.07 |
| Node --max-opt=0 (Ignition) | 1.26x | 1.06 | 1.01 | 1.55 | 1.53 | 1.53 |
| Node --jitless (no exec mem) | 1.23x | 1.04 | 0.96 | 1.54 | 1.48 | 1.67 |
| QuickJS-ng 0.18.0 | 1.16x | 1.15 | 1.11 | 1.21 | 1.18 | 0.98 |
| MochiBerry standalone native (interp) | 1.02x | 1.01 | 1.07 | 1.01 | 1.01 | 1.07 |
| MochiBerry interp + MochiLLI 0a threaded | 0.99x | 0.89 | 1.02 | 1.03 | 1.03 | 1.07 |
| MochiBerry mbvm AOT .mbc VM | 0.95x | 0.97 | 0.93 | 0.94 | 0.94 | 1.04 |
| Lumen --tier=bytecode | 0.23x | 0.23 | 0.20 | 0.25 | 0.21 | 0.49 |
| Lumen --tier=interp | 0.08x | 0.07 | 0.07 | 0.08 | 0.09 | 0.12 |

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

- switch reference: **33.411 ms**
- tier 0a threaded: **23.079 ms**
- tier 0b copy-and-patch native: **9.619 ms** (target <10 ms)

## 6. Catatan optimasi

- AUTO order: MochiLLI 0b/0a -> TurboJet -> stack interpreter; negatif decision di-cache di bytecode function (`jit_skip`), TurboJet 3-state (ok / sementara / reject permanen) + `MBJS_TJ_TRACE`; `mbjs_lli_prepare` satu pass cache; init VM targeted; `rt->lli_mode` inline di call path.
- TurboJet codegen: immediate fast paths (`x - 1`, `x < 2` tanpa push/pop literal), encoding imm mov ringkas (imm32 zero/sign-extend), safe-range check 5 instruksi (sar 53) menggantikan dua movabs; fib30 ~175 -> ~160 ms, other TJ workloads ikut membaik.
- MochiLLI cp: fusi compare+branch diperluas (lte/gt/gte/checked_lt + checked_if_false).
- MochiJIT: VectorJet(1) affine = LLVM ORC internal (startup 428 -> 16 ms); Auto tanpa probe ganda (56 -> 17 ms); `MJ_CC=mcc` cold compile 10x lebih cepat (40-56 ms vs 460-684 ms) dengan latensi loop ~0.34 ms (gcc ~0.20 ms); warm `.mbcd` startup ~2 ms (mcc) / ~12-13 ms (gcc).
